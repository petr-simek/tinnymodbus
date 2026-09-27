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
  sensors-i2c-read.py (Query legacy i2c registers, old ESPHome configs)
"""

import tinny

p = tinny.add_port(tinny.parser('Read the legacy per-sensor registers (0x12xx) kept for old configs.'))
args = tinny.finish(p.parse_args())

LEGACY = [
    # addr, name, decode, unit
    (0x1220, 'BH1750 illuminance', 'float', 'lx'),
    (0x1250, 'SHT31 temperature', 'float', '°C'),
    (0x1251, 'SHT31 humidity', 'float', '%RH'),
    (0x1260, 'SCD41 co2', 'int', 'ppm'),
    (0x1261, 'SCD41 temperature', 'int100', '°C'),
    (0x1262, 'SCD41 humidity', 'int100', '%RH'),
]

client = tinny.connect(args.port)
try:
    for addr, name, decode, unit in LEGACY:
        try:
            regs = tinny.read_input(client, args.idslave, addr, 2)
        except tinny.TinnyError:
            print('0x%04x %-20s: not in this firmware variant' % (addr, name))
            continue
        if decode == 'float':
            v = tinny.to_float(regs)
            text = '---' if v != v else '%.2f %s' % (v, unit)
        else:
            v = tinny.to_int32(regs)
            text = '%.2f %s' % (v / 100, unit) if decode == 'int100' else '%d %s' % (v, unit)
        print('0x%04x %-20s: %s' % (addr, name, text))
finally:
    client.close()
