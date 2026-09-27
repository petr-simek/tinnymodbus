/*********************************************************************
 * Software License Agreement (BSD License)
 *
 * Copyright (c) 2018, 2023
 *
 * Stefan Reichhard <s.reichhard@netMedia.pro>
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

  scd41.c (SCD41 CO2, temperature and humidity sensor)

*/

#include <util/delay.h>

#include "scd41.h"

#include "crc8.h"
#include "softi2c.h"


/*
 * send command with optional argument word
 */
static uint8_t scd41_cmd( uint16_t cmd, const uint16_t *arg )
{
    uint8_t ok = i2c_start( SCD41_ADDR << 1 ) &&
                 i2c_write( cmd >> 8 ) &&
                 i2c_write( cmd & 0xFF );

    if ( ok && arg )
    {
        uint8_t buf[2] = { *arg >> 8, *arg & 0xFF };
        ok = i2c_write( buf[0] ) &&
             i2c_write( buf[1] ) &&
             i2c_write( crc8_sensirion( buf, 2 ) );
    }

    i2c_stop();

    return ok;
}

/*
 * read words (each followed by CRC) of the last command
 */
static uint8_t scd41_read_words( uint16_t *words, uint8_t n )
{
    uint8_t buf[3];

    if ( ! i2c_start( (SCD41_ADDR << 1) | 0x1 ) )
    {
        i2c_stop();
        return 0;
    }

    uint8_t ok = 1;
    for ( uint8_t w = 0; w < n; w++ )
    {
        for ( uint8_t k = 0; k < 3; k++ )
            buf[k] = i2c_read( ( w == n - 1 ) && ( k == 2 ) );

        if ( crc8_sensirion( buf, 2 ) != buf[2] )
            ok = 0;

        words[w] = ((uint16_t) buf[0] << 8) | buf[1];
    }

    i2c_stop();

    return ok;
}

/*
 * send command, wait execution time, read response words
 */
static uint8_t scd41_query( uint16_t cmd, uint16_t *words, uint8_t n )
{
    if ( ! scd41_cmd( cmd, 0 ) )
        return 0;

    _delay_ms( 1 );

    return scd41_read_words( words, n );
}


uint8_t scd41_start( void )
{
    return scd41_cmd( SCD41_START_LOW_POWER_PERIODIC_MEASUREMENT, 0 );
}


uint8_t scd41_data_ready( void )
{
    uint16_t status;

    if ( ! scd41_query( SCD41_GET_DATA_READY_STATUS, &status, 1 ) )
        return 0;

    return ( status & 0x07FF ) != 0;
}


uint8_t scd41_read( uint16_t *co2, int16_t *temp, int16_t *humi )
{
    uint16_t w[3];

    if ( ! scd41_query( SCD41_READ_MEASUREMENT, w, 3 ) )
        return 0;

    *co2  = w[0];
    *temp = (int16_t)( ( 17500UL * w[1] ) >> 16 ) - 4500;
    *humi = (int16_t)( ( 10000UL * w[2] ) >> 16 );

    return 1;
}


uint8_t scd41_set_pressure( uint16_t pressure )
{
    return scd41_cmd( SCD41_SET_AMBIENT_PRESSURE, &pressure );
}


uint8_t scd41_frc( uint16_t co2_ref, int16_t *correction )
{
    uint16_t w = 0xFFFF;
    uint8_t ok;

    // FRC is only accepted in idle mode
    scd41_cmd( SCD41_STOP_PERIODIC_MEASUREMENT, 0 );
    _delay_ms( 500 );

    ok = scd41_cmd( SCD41_PERFORM_FORCED_RECALIBRATION, &co2_ref );
    _delay_ms( 400 );
    ok = ok && scd41_read_words( &w, 1 ) && ( w != 0xFFFF );

    scd41_start();

    *correction = (int16_t)( w - 0x8000 );

    return ok;
}
