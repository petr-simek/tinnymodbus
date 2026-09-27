#!/usr/bin/env python3

"""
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
"""

"""
  scd41-calibrate.py (SCD41 ambient pressure and forced calibration, variant co2)
"""

import time

import tinny

p = tinny.parser('Set SCD41 ambient pressure or run forced recalibration (FRC).')
sub = p.add_subparsers(dest='cmd', required=True)
sp = sub.add_parser('pressure', help='set ambient pressure (stored in EEPROM)')
sp.add_argument('hpa', type=int, help='700-1400 hPa')
tinny.add_port(sp)
sf = sub.add_parser('frc', help='forced recalibration, sensor must be in the reference air for 3+ minutes')
sf.add_argument('ppm', type=int, help='reference CO2 concentration, 400-2000 ppm (outside air ~420)')
tinny.add_port(sf)
args = tinny.finish(p.parse_args())

client = tinny.connect(args.port)
try:
    if args.cmd == 'pressure':
        tinny.write(client, args.idslave, 0x1263, args.hpa)
        print('ambient pressure set to %d hPa' % args.hpa)
    else:
        tinny.write(client, args.idslave, 0x1264, args.ppm)
        # the calibration runs after the answer (~0.9 s)
        time.sleep(1.5)
        corr = tinny.read_input(client, args.idslave, tinny.REG_FRC)[0]
        if corr == tinny.INVALID16:
            print('forced recalibration failed')
        else:
            print('forced recalibration done, correction %+d ppm' % tinny.s16(corr))
except tinny.TinnyError as e:
    print('error:', e)
finally:
    client.close()
