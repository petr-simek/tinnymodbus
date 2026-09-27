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

  scd41.h (SCD41 CO2, temperature and humidity sensor)

*/

#ifndef _SCD41_H
#define _SCD41_H


#include <avr/io.h>


#define SCD41_ADDR 0x62

#define SCD41_READ_MEASUREMENT 0xEC05
#define SCD41_STOP_PERIODIC_MEASUREMENT 0x3F86
#define SCD41_SET_AMBIENT_PRESSURE 0xE000
#define SCD41_PERFORM_FORCED_RECALIBRATION 0x362F
#define SCD41_START_LOW_POWER_PERIODIC_MEASUREMENT 0x21AC
#define SCD41_GET_DATA_READY_STATUS 0xE4B8

// start low power periodic measurement (new value every 30 s)
uint8_t scd41_start( void );
// 1 if a new measurement is ready
uint8_t scd41_data_ready( void );
// co2 in ppm, temp in 0.01 °C, humi in 0.01 %RH, returns 0 on NACK / CRC error
uint8_t scd41_read( uint16_t *co2, int16_t *temp, int16_t *humi );
// ambient pressure compensation (hPa), allowed during periodic measurement
uint8_t scd41_set_pressure( uint16_t pressure );
// forced recalibration to co2_ref ppm (blocks ~0.9 s)
// correction in ppm, returns 0 on failure
uint8_t scd41_frc( uint16_t co2_ref, int16_t *correction );


#endif
