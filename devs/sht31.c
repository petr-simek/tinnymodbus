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

  sht31.c (SHT31 temperature and humidity sensor)

*/

#include "sht31.h"

#include "crc8.h"
#include "softi2c.h"


/*
 * trigger single shot measurement
 */
uint8_t sht31_start( void )
{
    uint8_t ok = i2c_start( SHT31_ADDR << 1 ) &&
                 i2c_write( SHT31_MEAS_HIGHREP >> 8 ) &&
                 i2c_write( SHT31_MEAS_HIGHREP & 0xFF );
    i2c_stop();

    return ok;
}

/*
 * read sensor measurements
 */
uint8_t sht31_read( int16_t *temp, int16_t *humi )
{
    uint8_t buffer[6];

    // NACK while measurement is still running
    if ( ! i2c_start( (SHT31_ADDR << 1) | 0x1 ) )
    {
        i2c_stop();
        return 0;
    }

    for ( uint8_t idx = 0; idx < 6; idx++ )
        buffer[idx] = i2c_read( idx == 5 );

    i2c_stop();

    if ( ( crc8_sensirion( &buffer[0], 2 ) != buffer[2] ) ||
         ( crc8_sensirion( &buffer[3], 2 ) != buffer[5] ) )
        return 0;

    uint16_t rawTemperature = ((uint16_t) buffer[0] << 8) | buffer[1];
    uint16_t rawHumidity    = ((uint16_t) buffer[3] << 8) | buffer[4];

    // T = -45 + 175 * raw / 2^16, RH = 100 * raw / 2^16 (x100)
    *temp = (int16_t)( ( 17500UL * rawTemperature ) >> 16 ) - 4500;
    *humi = (int16_t)( ( 10000UL * rawHumidity ) >> 16 );

    return 1;
}
