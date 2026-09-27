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

  ds18b20.c (DS18B20 temperature sensor)

*/

#include "1wire.h"
#include "ds18b20.h"



/*
 * start conversion on all devices
 */
uint8_t ds18b20StartConversion(uint8_t bus)
{
    if ( ! oneWireDetectPresence(bus) )
      return 0;

    oneWireSkipRom(bus);
    oneWireSendByte(DS18B20_START_CONVERSION, bus);

#ifdef ONEWIRE_USE_PARASITIC_POWER
    ONEWIRE_RELEASE_BUS(bus);
#endif

    return 1;
}

/*
 * read sensor mesurement
 */
uint8_t ds18b20ReadScratchpad(uint8_t bus, uint8_t * id, int16_t * temp)
{
    if ( ! oneWireDetectPresence(bus) )
      return 0;

    oneWireMatchRom(id, bus);
    oneWireSendByte(DS18B20_READ_SCRATCHPAD, bus);

    uint8_t pad[9];
    uint8_t crc = 0x00;
    for( uint8_t k = 0; k < 9; k++ )
    {
      pad[k] = oneWireReceiveByte(bus);
      if ( k < 8 )
        crc = oneWireCrc8(pad[k], crc);
    }

    // missing device reads all ones and passes the CRC check
    if ( ( crc != pad[8] ) || ( pad[4] == 0xFF ) )
      return 0;

    *temp = (int16_t)( ((uint16_t)pad[1] << 8) | pad[0] );

    return 1;
}
