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

  bh1750.c (BH1750 light sensor)

*/

#include "bh1750.h"

#include "softi2c.h"


static uint8_t bh1750_cmd( uint8_t cmd )
{
    uint8_t ok = i2c_start( BH1750_I2CADDR << 1 ) &&
                 i2c_write( cmd );
    i2c_stop();

    return ok;
}

/*
 * init sensor (first value is ready after ~180 ms)
 */
uint8_t bh1750_init( void )
{
    return bh1750_cmd( BH1750_POWER_ON ) &&
           bh1750_cmd( CONTINUOUS_HIGH_RES_MODE );
}

/*
 * read sensor measurment
 */
uint8_t bh1750_read( uint16_t *raw )
{
    if ( ! i2c_start( (BH1750_I2CADDR << 1) | 0x1 ) )
    {
        i2c_stop();
        return 0;
    }

    uint8_t msb = i2c_read( 0 );
    uint8_t lsb = i2c_read( 1 );

    i2c_stop();

    *raw = ((uint16_t)msb << 8) | lsb;

    return 1;
}
