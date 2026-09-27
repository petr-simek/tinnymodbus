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
  sensors-read.py (Query all sensors values)
"""

import time

import tinny

p = tinny.parser('Read device info and the cached measurement block (0x1000).')
p.add_argument('-w', '--watch', type=float, metavar='SEC', help='repeat every SEC seconds')
args = tinny.finish(tinny.add_port(p).parse_args())

client = tinny.connect(args.port)
try:
    dev = args.idslave
    print('port %s address %d' % (args.port, dev))
    print('software version : %s' % tinny.version(client, dev))
    print('chip Vcc         : %.2f V' % tinny.to_float(tinny.read_holding(client, dev, 0x0003, 2)))
    print('chip temperature : %.1f °C' % tinny.to_float(tinny.read_holding(client, dev, 0x0004, 2)))
    print('temp offset      : %+.1f °C' % (tinny.s16(tinny.read_holding(client, dev, 0x0011)[0]) / 10))
    print('humidity offset  : %+.1f %%RH' % (tinny.s16(tinny.read_holding(client, dev, 0x0021)[0]) / 10))

    while True:
        d = tinny.read_data(client, dev)
        flags = [f for i, f in enumerate(tinny.STATUS_FLAGS) if d['status'] & (1 << i)]
        print('')
        print('variant          : %s' % tinny.VARIANTS.get(d['variant'], d['variant']))
        print('valid            : %s' % (' '.join(flags) or '-'))
        print('temperature      : %s' % tinny.fmt(d['temp'], '°C'))
        print('humidity         : %s' % tinny.fmt(d['humi'], '%RH'))
        print('pressure         : %s' % tinny.fmt(d['pres'], 'hPa', 1))
        print('co2              : %s' % tinny.fmt(d['co2'], 'ppm', 0))
        print('illuminance      : %s' % tinny.fmt(d['lux'], 'lx', 1))
        print('DS18B20          : %s' % tinny.fmt(d['ds'], '°C'))
        if not args.watch:
            break
        time.sleep(args.watch)
except tinny.TinnyError as e:
    print('error:', e)
except KeyboardInterrupt:
    pass
finally:
    client.close()
