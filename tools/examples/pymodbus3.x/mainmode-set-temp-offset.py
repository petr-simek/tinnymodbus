#!/usr/bin/env python3

"""
/*********************************************************************
 * Software License Agreement (BSD License)
 *
 * Copyright (c) 2018, 2023
 *
 * Balint Cristian <cristian dot balint at gmail dot com>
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
"""

"""
  mainmode-set-temp-offset.py (calibrate Temperature Value)
"""

import tinny

p = tinny.parser('Read or set temperature calibration offset (stored in EEPROM).')
p.add_argument('offset', nargs='?',
               help='new offset in °C, -12.8 .. 12.7 (omit to only read it)')
args = tinny.add_port(p).parse_args()

# '[idslave] [port]' without offset: the port lands in offset
if args.offset is not None:
    try:
        args.offset = float(args.offset)
    except ValueError:
        if args.port:
            p.error('invalid offset %r' % args.offset)
        args.port, args.offset = args.offset, None
args = tinny.finish(args)

client = tinny.connect(args.port)
try:
    if args.offset is not None:
        tinny.write(client, args.idslave, 0x0011, tinny.offset_to_reg(args.offset))
    raw = tinny.s16(tinny.read_holding(client, args.idslave, 0x0011)[0])
    print('temperature offset : %+.1f °C' % (raw / 10))
    print('(applied to the next measurement, 0x1000 block and legacy registers)')
except tinny.TinnyError as e:
    print('error:', e)
finally:
    client.close()
