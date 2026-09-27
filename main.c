/*********************************************************************
 * Software License Agreement (BSD License)
 *
 * Copyright (c) 2018
 *
 * Balint Cristian <cristian dot balint at gmail dot com>
 *
 * TinnyModbus
 *
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions
 *  are met:
 *
 *   * Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *
 *   * Redistributions in binary form must reproduce the above
 *     copyright notice, this list of conditions and the following
 *     disclaimer in the documentation and/or other materials provided
 *     with the distribution.
 *
 *   * Neither the name of the copyright holders nor the names of its
 *     contributors may be used to endorse or promote products derived
 *     from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 *  "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 *  LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 *  FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
 *  COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
 *  INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 *  BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 *  LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 *  CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 *  LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
 *  ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 *
 *********************************************************************/

/*

  main.c (Main application)

  Sensors are measured in background (Timer1 tick ~0.52 s) and cached,
  modbus requests are answered from RAM. See MODBUS.md for register map.

*/

#include <avr/io.h>
#include <avr/wdt.h>
#include <avr/eeprom.h>
#include <avr/pgmspace.h>
#include <avr/interrupt.h>

#include <util/delay.h>

#include "crc16.h"
#include "usiuartx.h"
#include "softi2c.h"

#ifdef DS18B20
#include "1wire.h"
#include "ds18b20.h"
#endif

#ifdef SHT31
#include "sht31.h"
#endif

#ifdef BH1750
#include "bh1750.h"
#endif

#ifdef SCD41
#include "scd41.h"
#endif

#include "atsens.h"
extern float sensVcc;
extern float sensTmp;
extern uint8_t EEData[];

// DS18B20 1wire and I2C SDA share pin PB4: the DS18B20 answers every low pulse while it
// converts (and takes long SDA lows of slow I2C as reset), so I2C is paused from the start
// of the conversion until the scratchpads are read, and I2C runs at ~90 kHz (make.sh)
#if defined(DS18B20) && ( defined(SHT31) || defined(BH1750) || defined(SCD41) )
#define SHARED_PB4
#endif

// firmware variant (high byte of status register)
#if defined(SCD41) && defined(DS18B20)
#define VARIANT 5
#elif defined(SHT31) && defined(DS18B20)
#define VARIANT 4
#elif defined(SCD41)
#define VARIANT 3
#elif defined(DS18B20)
#define VARIANT 2
#else
#define VARIANT 1
#endif

// software version string
static const char PROGMEM SWVers[4] = "0.69"; // 4 octet ASCII

/*
 * cached measurements (input registers 0x1000-0x1007)
 */
#define REG_DATA        0x1000
#define REG_DATA_LEN    8
#define REG_FRC         0x1010
#define REG_I2C_SCAN    0x1200

// read_holding()/read_input() result: answer with exception 0x06 (server device busy)
#define READ_BUSY       0xFF

#define INVALID16       ((int16_t)0x8000)
#define INVALID32       0xFFFFFFFFUL

// status register flags (value is valid)
#define ST_TEMP         0x01
#define ST_HUMI         0x02
#define ST_PRES         0x04
#define ST_CO2          0x08
#define ST_LUX          0x10
#define ST_DS           0x20

// keep last value on sporadic errors
#define MAX_FAILS       3

static uint8_t  status;
static int16_t  val_temp = INVALID16;   // 0.01 °C
static int16_t  val_humi = INVALID16;   // 0.01 %RH
static uint16_t val_co2  = 0x8000;      // ppm
static uint32_t val_lux  = INVALID32;   // 0.1 lx
static int16_t  val_ds   = INVALID16;   // 0.01 °C, first DS18B20

// calibration offsets (0.1 °C / 0.1 %RH)
static int8_t off_temp;
static int8_t off_humi;

static uint8_t tick;

/*
 * RC oscillator calibration (see MODBUS.md, tools/examples/pymodbus3.x/calibrate.py)
 */
#define EE_OSCCAL        5

// change OSCCAL in single steps, big jumps may upset the running clock
static void osccal_set( uint8_t value )
{
    while ( OSCCAL != value )
    {
        OSCCAL += ( value > OSCCAL ) ? 1 : -1;
        _delay_us( 50 );
    }
}

static uint16_t cal_ticks;

/*
 * measure the low time of `count` 0x00 bytes sent by the master (start bit + 8 zero bits)
 * with Timer1 at clk/8, result in 1 us ticks of the *actual* clock (0 = timeout)
 */
static void osccal_measure( uint8_t count )
{
    // wait until the echo left the wire
    while ( usiuartx_tx_has_data() );
    _delay_ms( 1 );

    cli();
    uint8_t tccr = TCCR1;
    TCCR1 = _BV(CS12);  // clk/8
    uint16_t sum = 0;

    for ( uint8_t k = 0; k < count; k++ )
    {
        uint32_t timeout = 0;
        while ( PINB & _BV(PB0) )             // idle high, wait for start bit
        {
            if ( ++timeout > 400000UL )       // ~0.3 s
            {
                sum = 0;
                goto done;
            }
        }
        TCNT1 = 0;
        TIFR = _BV(TOV1);
        uint8_t ovf = 0;
        while ( ! ( PINB & _BV(PB0) ) )
        {
            if ( TIFR & _BV(TOV1) )
            {
                TIFR = _BV(TOV1);
                if ( ++ovf > 2 )              // not a 0x00 byte (break / noise)
                {
                    sum = 0;
                    goto done;
                }
            }
        }
        sum += TCNT1 + ( ovf << 8 );
    }

done:
    cal_ticks = sum;
    TCCR1 = tccr;
    TIFR = _BV(TOV1);
    wdt_reset();
    // drop a reception the measured bytes may have started in the USI UART
    TCCR0B = 0;
    TIMSK &= ~_BV(TOIE0);
    TIFR = _BV(TOV0);
    USICR = 0;
    USISR = 0xF0;
    GIFR = _BV(PCIF);
    usiuartx_init();
    sei();
}

#if defined(SHT31) || defined(BH1750) || defined(DS18B20)
/*
 * count failure, returns 1 once the value should be dropped
 */
static uint8_t failed( uint8_t *fails )
{
    if ( *fails < MAX_FAILS )
        (*fails)++;

    return *fails >= MAX_FAILS;
}
#endif

#if defined(SHT31) || defined(SCD41)
static void store_temp_humi( int16_t t, int16_t h )
{
    h += off_humi * 10;
    if ( h < 0 ) h = 0;
    if ( h > 10000 ) h = 10000;

    val_temp = t + off_temp * 10;
    val_humi = h;
    status |= ST_TEMP | ST_HUMI;
}

static void drop_temp_humi( void )
{
    val_temp = INVALID16;
    val_humi = INVALID16;
    status &= ~( ST_TEMP | ST_HUMI );
}
#endif

#ifdef SHT31
static uint8_t sht_fails;
static uint8_t sht_pending;
#endif

#ifdef BH1750
static uint8_t bh_fails;
static uint8_t bh_ready;
#endif

#ifdef SCD41
static uint8_t scd_age;
static int16_t scd_frc = INVALID16;

static void scd41_init( void )
{
    uint16_t pressure = (eeprom_read_byte(&EEData[3]) << 8) | eeprom_read_byte(&EEData[4]);
    if ( pressure >= 700 && pressure <= 1400 )
        scd41_set_pressure( pressure );

    scd41_start();
}
#endif

#ifdef DS18B20
static oneWireDevice devices[MAX_DEVICES];
static int16_t ds_temp[MAX_DEVICES];    // 1/16 °C
static uint8_t ds_fails[MAX_DEVICES];
static uint8_t ds_count;
static uint8_t ds_converting;

static void ds_search( void )
{
    static oneWireDevice found[MAX_DEVICES];
    uint8_t count = 0;

    // a failed search (CRC, disturbed slot) keeps the known devices
    if ( oneWireSearchBuses( found, MAX_DEVICES, BUS ) != ONEWIRE_SEARCH_COMPLETE )
        return;

    for ( uint8_t k = 0; k < MAX_DEVICES; k++ )
    {
        devices[k] = found[k];
        if ( found[k].bus == BUS )
            count++;
    }

    if ( count != ds_count )
        for ( uint8_t k = 0; k < MAX_DEVICES; k++ )
        {
            ds_temp[k]  = INVALID16;
            ds_fails[k] = 0;
        }

    ds_count = count;
}
#endif

#ifdef SHARED_PB4
// no I2C while the DS18B20 converts (it would drive SDA)
#define I2C_FREE()  ( ! ds_converting )
#else
#define I2C_FREE()  1
#endif

/*
 * background measurement, called every Timer1 overflow (~0.52 s)
 * order matters with SHARED_PB4: the I2C sensors run before the DS18B20 conversion starts
 */
static void sensors_tick( void )
{
    tick++;

    #ifdef SHT31
    // ~4 s cycle: trigger, fetch on the next tick (or later, the result waits in the sensor)
    if ( ( ( tick & 0x07 ) == 0 ) && I2C_FREE() )
    {
        sht_pending = sht31_start();
        if ( ! sht_pending && failed( &sht_fails ) )
            drop_temp_humi();
    }
    else if ( sht_pending && I2C_FREE() )
    {
        int16_t t, h;

        sht_pending = 0;
        if ( sht31_read( &t, &h ) )
        {
            store_temp_humi( t, h );
            sht_fails = 0;
        }
        else if ( failed( &sht_fails ) )
            drop_temp_humi();
    }
    #endif

    #ifdef BH1750
    // ~2 s cycle, (re)init when missing
    if ( ( ( tick & 0x03 ) == 2 ) && I2C_FREE() )
    {
        uint16_t raw;

        if ( bh_ready && bh1750_read( &raw ) )
        {
            val_lux = (uint32_t)raw * 25 / 3; // raw / 1.2 * 10
            status |= ST_LUX;
            bh_fails = 0;
        }
        else
        {
            if ( failed( &bh_fails ) )
            {
                val_lux = INVALID32;
                status &= ~ST_LUX;
            }
            bh_ready = bh1750_init();
        }
    }
    #endif

    #ifdef SCD41
    // low power mode gives a value every 30 s, poll every ~2 s
    if ( ( ( tick & 0x03 ) == 1 ) && I2C_FREE() )
    {
        uint16_t co2;
        int16_t t, h;

        if ( scd41_data_ready() && scd41_read( &co2, &t, &h ) )
        {
            val_co2 = co2;
            status |= ST_CO2;
            store_temp_humi( t, h );
            scd_age = 0;
        }
        else if ( ++scd_age >= 40 ) // nothing for ~80 s
        {
            scd_age = 0;
            val_co2 = 0x8000;
            status &= ~ST_CO2;
            drop_temp_humi();
            scd41_init();
        }
    }
    #endif

    #ifdef DS18B20
    // ~8 s cycle: search (when empty or every ~2 min), convert, read
    uint8_t ph = tick & 0x0F;

    if ( ( ph == 0 ) && ( ( ds_count == 0 ) || ( tick == 0 ) ) )
        ds_search();

    if ( ( ph == 1 ) && ds_count )
        ds_converting = ds18b20StartConversion( BUS );

    if ( ph == 4 )
    {
        for ( uint8_t k = 0; k < ds_count; k++ )
        {
            int16_t raw;

            // 85 °C is the power-on value (conversion did not run)
            if ( ds_converting &&
                 ds18b20ReadScratchpad( BUS, devices[k].id, &raw ) &&
                 ( raw != 0x0550 ) )
            {
                ds_temp[k]  = raw;
                ds_fails[k] = 0;
            }
            else if ( failed( &ds_fails[k] ) )
                ds_temp[k] = INVALID16;
        }
        ds_converting = 0;

        if ( ds_count && ( ds_temp[0] != INVALID16 ) )
        {
            val_ds = (int16_t)( (int32_t)ds_temp[0] * 25 / 4 ); // 1/16 -> 1/100
            status |= ST_DS;
        }
        else
        {
            val_ds = INVALID16;
            status &= ~ST_DS;
        }

        #ifndef SHARED_PB4
        // DS18B20 only: it is also the main temperature (with the calibration offset)
        val_temp = ( val_ds == INVALID16 ) ? INVALID16 : val_ds + off_temp * 10;
        if ( val_ds == INVALID16 )
            status &= ~ST_TEMP;
        else
            status |= ST_TEMP;
        #endif
    }
    #endif
}

/*
 * modbus frame helpers
 */
static uint8_t sendbuff[3 + 2 * REG_DATA_LEN + 2];

static void send_modbus_array( uint8_t *buff, const uint8_t len )
{
    // calc checksum
    uint16_t csum = clcCRC16( buff, len-2 );

    // insert checksum
    buff[len-2] = csum & 0xFF;
    buff[len-1] = csum >> 8;

    // send over rs485 wire
    usiuartx_tx_array( &buff[0], len );
}

static void put16( uint8_t *p, uint16_t v )
{
    p[0] = v >> 8;
    p[1] = v & 0xFF;
}

static void put32( uint8_t *p, uint32_t v )
{
    put16( &p[0], v >> 16 );
    put16( &p[2], v & 0xFFFF );
}

static void putf( uint8_t *p, float f )
{
    union { float f; uint32_t u; } v = { .f = f };
    put32( p, v.u );
}

#ifdef SHT31
// legacy FP32 registers, NaN when invalid
static void putf100( uint8_t *p, int16_t v )
{
    if ( v == INVALID16 )
        put32( p, 0x7FC00000UL );
    else
        putf( p, v / 100.0f );
}
#endif

static uint16_t data_reg( uint8_t idx )
{
    switch ( idx )
    {
        case 0: return ( VARIANT << 8 ) | status;
        case 1: return val_temp;
        case 2: return val_humi;
        case 3: return INVALID16; // pressure (reserved)
        case 4: return val_co2;
        case 5: return val_lux >> 16;
        case 6: return val_lux & 0xFFFF;
        default: return val_ds;
    }
}

/*
 * read holding registers (0x03), returns data length or 0 (illegal address)
 */
static uint8_t read_holding( uint16_t daddr, uint16_t dnums )
{
    uint8_t *d = &sendbuff[3];

    if ( ( daddr == 0x0000 ) && ( dnums == 1 ) )
    {
        put16( d, 0x0000 ); // main app mode
        return 2;
    }

    if ( ( daddr == 0x0001 ) && ( dnums == 2 ) )
    {
        for ( uint8_t k = 0; k < 4; k++ )
            d[k] = pgm_read_byte( &SWVers[k] );
        return 4;
    }

    if ( ( daddr == 0x0002 ) && ( dnums == 1 ) )
    {
        put16( d, eeprom_read_byte( &EEData[0] ) );
        return 2;
    }

    if ( ( ( daddr == 0x0003 ) || ( daddr == 0x0004 ) ) && ( dnums == 2 ) )
    {
        getSens( 4 );
        putf( d, ( daddr == 0x0003 ) ? sensVcc : sensTmp );
        return 4;
    }

    if ( ( daddr == 0x0011 ) && ( dnums == 1 ) )
    {
        put16( d, off_temp );
        return 2;
    }

    if ( ( daddr == 0x0021 ) && ( dnums == 1 ) )
    {
        put16( d, off_humi );
        return 2;
    }

    // oscillator calibration: current OSCCAL, last measurement, stored value
    if ( ( daddr == 0x00C0 ) && ( dnums == 1 ) )
    {
        put16( d, OSCCAL );
        return 2;
    }

    if ( ( daddr == 0x00C1 ) && ( dnums == 1 ) )
    {
        put16( d, cal_ticks );
        return 2;
    }

    if ( ( daddr == 0x00C2 ) && ( dnums == 1 ) )
    {
        put16( d, eeprom_read_byte( &EEData[EE_OSCCAL] ) );
        return 2;
    }

    return 0;
}

/*
 * read input registers (0x04), returns data length or 0 (illegal address)
 */
static uint8_t read_input( uint16_t daddr, uint16_t dnums )
{
    uint8_t *d = &sendbuff[3];

    // cached data block
    // (dnums checked first, 16 bit sum could wrap)
    if ( ( daddr >= REG_DATA ) && ( dnums >= 1 ) && ( dnums <= REG_DATA_LEN ) &&
         ( daddr - REG_DATA + dnums <= REG_DATA_LEN ) )
    {
        for ( uint8_t k = 0; k < dnums; k++ )
            put16( &d[2*k], data_reg( daddr - REG_DATA + k ) );
        return 2 * dnums;
    }

    #if defined(SHT31) || defined(BH1750) || defined(SCD41)
    // I2C scan (diagnostics): first 1-4 answering addresses, 0 = none
    if ( ( daddr == REG_I2C_SCAN ) && ( dnums >= 1 ) && ( dnums <= 4 ) )
    {
        if ( ! I2C_FREE() )
            return READ_BUSY;

        uint8_t found = 0;
        for ( uint8_t k = 0; k < 2 * dnums; k++ )
            d[k] = 0;
        for ( uint8_t a = 1; ( a < 0x78 ) && ( found < dnums ); a++ )
        {
            if ( i2c_start( a << 1 ) )
            {
                d[2 * found + 1] = a;
                found++;
            }
            i2c_stop();
        }
        return 2 * dnums;
    }
    #endif

    #ifdef SCD41
    if ( ( daddr == REG_FRC ) && ( dnums == 1 ) )
    {
        put16( d, scd_frc );
        return 2;
    }
    #endif

    //
    // legacy registers (kept until all ESPHome configs use 0x1000 block)
    //

    #ifdef DS18B20
    if ( ( daddr == 0x0000 ) && ( dnums == 1 ) )
    {
        put16( d, MAX_DEVICES );
        return 2;
    }

    if ( ( daddr == 0x0001 ) && ( dnums == 1 ) )
    {
        put16( d, ds_count );
        return 2;
    }

    if ( ( daddr >= 0x0100 ) && ( daddr < 0x0100 + ds_count ) && ( dnums == 4 ) )
    {
        for ( uint8_t k = 0; k < 8; k++ )
            d[k] = devices[daddr - 0x0100].id[k];
        return 8;
    }

    if ( ( daddr >= 0x0200 ) && ( daddr < 0x0200 + ds_count ) && ( dnums == 2 ) )
    {
        int16_t raw = ds_temp[daddr - 0x0200];

        if ( raw == INVALID16 )
            put32( d, 0x7FC00000UL );
        else
            putf( d, raw * 0.0625f );
        return 4;
    }
    #endif

    #ifdef BH1750
    if ( ( daddr == 0x1220 ) && ( dnums == 2 ) )
    {
        if ( val_lux == INVALID32 )
            put32( d, 0x7FC00000UL );
        else
            putf( d, val_lux / 10.0f );
        return 4;
    }
    #endif

    #ifdef SHT31
    if ( ( ( daddr == 0x1250 ) || ( daddr == 0x1251 ) ) && ( dnums == 2 ) )
    {
        putf100( d, ( daddr == 0x1250 ) ? val_temp : val_humi );
        return 4;
    }
    #endif

    #ifdef SCD41
    if ( ( daddr >= 0x1260 ) && ( daddr <= 0x1262 ) && ( dnums == 2 ) )
    {
        int32_t v = ( daddr == 0x1260 ) ? (int32_t)val_co2 :
                    ( daddr == 0x1261 ) ? val_temp : val_humi;
        put32( d, v );
        return 4;
    }
    #endif

    return 0;
}

/*
 * main app
 */
int main(void)
{

    cli();

    // calibrated RC oscillator (before the UART starts)
    uint8_t cal = eeprom_read_byte(&EEData[EE_OSCCAL]);
    if ( cal != 0xFF )
        osccal_set( cal );

    // fetch own slave address from EEPROM
    uint8_t IdSv = eeprom_read_byte(&EEData[0]);

    // calibration offsets
    off_temp = (int8_t)eeprom_read_byte(&EEData[1]);
    off_humi = (int8_t)eeprom_read_byte(&EEData[2]);

    // Timer1 free running, clk/16384 -> overflow every ~0.52 s
    TCCR1 = _BV(CS13) | _BV(CS12) | _BV(CS11) | _BV(CS10);

    #ifdef DS18B20
    // 1w pin init
    oneWireInit(BUS);
    #endif

    // init UART
    usiuartx_init();

    sei();

    #if defined(SHT31) || defined(BH1750) || defined(SCD41)
    i2c_init();
    #endif

    #ifdef BH1750
    bh_ready = bh1750_init();
    #endif

    #ifdef SCD41
    scd41_init();
    #endif

    /*
     * receive buffer for modbus frame (fcode = 3,4,6)
     *  ____________________________________________
     * |   1x   |   1x   |   2x   |   2x   |   2x   |
     * |--------+--------+--------+--------+--------|
     * | S addr | F code | D addr | D nums | CRC16  |
     * |________|________|________|________|________|
     *
     */
    uint8_t modbus[8];


    for (;;)
    {
        wdt_reset(); // clear watchdog

        if ( ! usiuartx_rx_has_data() )
        {
            // measure only while the bus is idle
            if ( TIFR & _BV(TOV1) )
            {
                TIFR = _BV(TOV1);
                sensors_tick();
            }
            continue;
        }

        _delay_ms( 5 );  // wait a while for all the data to come

        while ( usiuartx_rx_has_data() ) // check if there is data in the internal buffer
        {
            // shift chain data to left
            for (uint8_t k = 1; k < 8; k++)
                modbus[k-1] = modbus[k];

            // push into chain the new byte
            modbus[7] = usiuartx_rx_byte();  // receive a byte

            // is our address ?
            // only 3,4,6 function code ?
            if ( ( modbus[0] != IdSv ) ||
                 ( ( modbus[1] != 0x03 ) &&
                   ( modbus[1] != 0x04 ) &&
                   ( modbus[1] != 0x06 ) ) )
                continue;

            // is short crc valid ?
            uint16_t crc16 = modbus[6];
            crc16 |= (uint16_t)modbus[7] << 8;

            if ( crc16 != clcCRC16( modbus, 6 ) )
                continue;

            //
            // Process MODBUS command
            //

            // data address
            uint16_t daddr = ((uint16_t)modbus[2] << 8) | modbus[3];

            // data amount (or value for 0x06)
            uint16_t dnums = ((uint16_t)modbus[4] << 8) | modbus[5];

            // fill header
            sendbuff[0] = IdSv;      // slv addr
            sendbuff[1] = modbus[1]; // fcode

            uint8_t excode = 0x02;   // illegal data address

            if ( modbus[1] != 0x06 )
            {
                uint8_t len = ( modbus[1] == 0x03 ) ? read_holding( daddr, dnums )
                                                    : read_input( daddr, dnums );
                if ( len == READ_BUSY )
                {
                    excode = 0x06;  // server device busy
                }
                else if ( len )
                {
                    sendbuff[2] = len;
                    send_modbus_array( &sendbuff[0], len + 5 );
                    continue;
                }
            }
            else
            {
                // change MODE (jump LOADER)
                if ( ( daddr == 0x0000 ) && ( dnums == 0x0001 ) )
                {
                    // confirm mode switch
                    usiuartx_tx_array( &modbus[0], 8 );

                    _delay_ms( 50 );

                    cli(); // suspend all interrupts

                    // jump LOADER
                    asm volatile
                    (

                        // 'FLASH' message into stack
                        "  ldi   r30, 0x42                           \n\t" // 'B'
                        "  push  r30                                 \n\t"
                        "  ldi   r30, 0x4F                           \n\t" // 'O'
                        "  push  r30                                 \n\t"
                        "  ldi   r30, 0x4F                           \n\t" // 'O'
                        "  push  r30                                 \n\t"
                        "  ldi   r30, 0x54                           \n\t" // 'T'
                        "  push  r30                                 \n\t"

                        // jump into bootloader (0x1C00)
                        "  ldi   r30, 0x00                           \n\t"
                        "  ldi   r31, 0x0E                           \n\t"
                        "  ijmp                                      \n\t"
                    );
                }
                if ( daddr == 0x0000 )
                    excode = 0x03; // illegal data value

                // write ID SLAVE (0x01 - 0xfe)
                if ( daddr == 0x0001 )
                {
                    if ( ( dnums > 0x00 ) && ( dnums < 0xff ) )
                    {
                        usiuartx_tx_array( &modbus[0], 8 );
                        IdSv = dnums;
                        eeprom_write_byte( &EEData[0], IdSv );
                        continue;
                    }
                    excode = 0x03; // illegal data value
                }

                // calibration offsets, int8 in 0.1 units (0..255 or sign extended)
                if ( ( daddr == 0x0011 ) || ( daddr == 0x0021 ) )
                {
                    if ( ( modbus[4] == 0x00 ) || ( modbus[4] == 0xFF ) )
                    {
                        usiuartx_tx_array( &modbus[0], 8 );
                        if ( daddr == 0x0011 )
                        {
                            off_temp = (int8_t)modbus[5];
                            eeprom_write_byte( &EEData[1], modbus[5] );
                        }
                        else
                        {
                            off_humi = (int8_t)modbus[5];
                            eeprom_write_byte( &EEData[2], modbus[5] );
                        }
                        continue;
                    }
                    excode = 0x03;
                }

                // oscillator calibration
                if ( daddr == 0x00C0 )
                {
                    if ( modbus[4] == 0x00 )
                    {
                        usiuartx_tx_array( &modbus[0], 8 );
                        while ( usiuartx_tx_has_data() );
                        _delay_ms( 1 );
                        osccal_set( modbus[5] );
                        continue;
                    }
                    excode = 0x03;
                }

                // measure the next N (1-32) 0x00 bytes, result in holding 0x00C1
                if ( daddr == 0x00C1 )
                {
                    if ( ( dnums >= 1 ) && ( dnums <= 32 ) )
                    {
                        usiuartx_tx_array( &modbus[0], 8 );
                        osccal_measure( dnums );
                        continue;
                    }
                    excode = 0x03;
                }

                // 1 = store current OSCCAL, 0 = back to factory value (after reset)
                if ( daddr == 0x00C2 )
                {
                    if ( dnums <= 1 )
                    {
                        usiuartx_tx_array( &modbus[0], 8 );
                        eeprom_write_byte( &EEData[EE_OSCCAL], dnums ? OSCCAL : 0xFF );
                        continue;
                    }
                    excode = 0x03;
                }

                #ifdef SCD41
                // set SCD41 ambient pressure (700-1400 hPa)
                if ( daddr == 0x1263 )
                {
                    if ( ( dnums >= 700 ) && ( dnums <= 1400 ) )
                    {
                        usiuartx_tx_array( &modbus[0], 8 );
                        scd41_set_pressure( dnums );
                        eeprom_write_byte( &EEData[3], dnums >> 8 );
                        eeprom_write_byte( &EEData[4], dnums & 0xFF );
                        continue;
                    }
                    excode = 0x03;
                }

                // SCD41 forced calibration (400-2000 ppm), result in REG_FRC
                if ( daddr == 0x1264 )
                {
                    if ( ( dnums >= 400 ) && ( dnums <= 2000 ) )
                    {
                        // answer first, calibration blocks ~0.9 s
                        usiuartx_tx_array( &modbus[0], 8 );
                        if ( ! scd41_frc( dnums, &scd_frc ) )
                            scd_frc = INVALID16;
                        continue;
                    }
                    excode = 0x03;
                }
                #endif
            }

            // exception
            sendbuff[1] |= 0x80;
            sendbuff[2]  = excode;
            send_modbus_array( &sendbuff[0], 5 );

        } // end internal buffer
    } // end main loop

    return 0;
}
