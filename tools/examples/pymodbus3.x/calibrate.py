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
  calibrate.py (Calibrate the RC oscillator of a satellite, stored in EEPROM)

  The satellite measures the low time of 0x00 bytes (start + 8 zero bits) sent by the
  master with its own clock, the tool steps OSCCAL until the clock is within tolerance.
  Both the main app (38400 baud USI UART) and the bootloader (software UART) run off
  this clock.
"""

import os
import sys
import time

import serial

import tinny

p = tinny.parser('Measure / calibrate the satellite clock (OSCCAL).')
p.add_argument('--save', action='store_true', help='store the calibrated OSCCAL in EEPROM')
p.add_argument('--factory', action='store_true', help='forget the stored value (factory OSCCAL after reset)')
p.add_argument('--measure', action='store_true', help='only measure the current clock error')
args = tinny.finish(tinny.add_port(p).parse_args())

BAUD = tinny.MAIN_BAUD
COUNT = 32
TOLERANCE = 0.002  # 0.2 %
dev = args.idslave


def adapter_baud(port, baud):
    """Real baud rate of the USB adapter (CH340 rounds its divisor)."""
    name = os.path.basename(os.path.realpath(port))
    try:
        driver = os.path.basename(os.path.realpath('/sys/class/tty/%s/device/driver' % name))
    except OSError:
        driver = ''
    if 'ch341' not in driver:
        return baud
    # drivers/usb/serial/ch341.c: 48 MHz / (clk_div * div), nearest divisor
    ps = next(p for p in (3, 2, 1, 0) if baud > 48000000 // ((1 << (12 - 3 * p - 1)) * 512))
    clk_div = 1 << (12 - 3 * ps - 1)
    div = 48000000 // (clk_div * baud)
    if div < 9 or div > 255:
        div //= 2
        clk_div *= 2
    if 16 * 48000000 // (clk_div * div) - 16 * baud >= 16 * baud - 16 * 48000000 // (clk_div * (div + 1)):
        div += 1
    return 48000000 / (clk_div * div)


ser = serial.Serial(args.port, BAUD, timeout=0.5)
real_baud = adapter_baud(args.port, BAUD)


def request(pdu, answer_len):
    req = tinny.frame([dev] + pdu)
    for _ in range(3):
        ser.reset_input_buffer()
        ser.write(req)
        answer = ser.read(answer_len)
        if len(answer) == answer_len and tinny.crc16(answer[:-2]) == (answer[-2] | answer[-1] << 8):
            if answer[1] & 0x80:
                raise tinny.TinnyError('exception %d' % answer[2])
            return answer
    raise tinny.TinnyError('no answer to %s' % req.hex())


def read_reg(reg):
    answer = request([0x03, reg >> 8, reg & 0xFF, 0x00, 0x01], 7)
    return answer[3] << 8 | answer[4]


def write_reg(reg, value):
    request([0x06, reg >> 8, reg & 0xFF, value >> 8, value & 0xFF], 8)


def clock_ratio():
    """actual / nominal satellite clock, from the low time of COUNT 0x00 bytes."""
    write_reg(0x00C1, COUNT)
    # two extra bytes: the first may start before the satellite listens
    ser.write(bytes(COUNT + 2))
    ser.flush()
    time.sleep(0.05)
    ticks = read_reg(0x00C1)
    if ticks == 0:
        raise tinny.TinnyError('measurement failed (timeout)')
    expected = COUNT * 9 / real_baud * 1e6  # 1 MHz ticks at a perfect 8 MHz clock
    return ticks / expected


def measure(n=3):
    return sum(clock_ratio() for _ in range(n)) / n


try:
    cal = read_reg(0x00C0)
    stored = read_reg(0x00C2)
    ratio = measure()
    print('slave %d: OSCCAL 0x%02X (stored %s), clock %+.2f %% (%.3f MHz)'
          % (dev, cal, 'none' if stored == 0xFF else '0x%02X' % stored, (ratio - 1) * 100, 8 * ratio))

    if args.factory:
        write_reg(0x00C2, 0)
        print('stored calibration removed, factory OSCCAL after the next reset')
        sys.exit(0)
    if args.measure:
        sys.exit(0)

    # step OSCCAL towards the nominal clock (never across the 0x7F/0x80 range boundary)
    best = (abs(ratio - 1), cal, ratio)
    step = -1 if ratio > 1 else 1
    while abs(ratio - 1) > TOLERANCE:
        nxt = cal + step
        if nxt < 0 or nxt > 255 or (cal ^ nxt) & 0x80:
            break
        write_reg(0x00C0, nxt)
        cal = nxt
        new = measure()
        print('  OSCCAL 0x%02X: %+.2f %%' % (cal, (new - 1) * 100))
        if abs(new - 1) < best[0]:
            best = (abs(new - 1), cal, new)
        if (new - 1) * (ratio - 1) < 0:  # crossed the nominal clock
            break
        ratio = new

    _, cal, ratio = best
    write_reg(0x00C0, cal)
    ratio = measure(5)
    print('calibrated: OSCCAL 0x%02X, clock %+.2f %%' % (cal, (ratio - 1) * 100))
    if args.save:
        write_reg(0x00C2, 1)
        print('stored in EEPROM (0x%02X), used from the next start' % read_reg(0x00C2))
    else:
        print('not stored, run with --save to keep it after a reset')
except tinny.TinnyError as e:
    sys.exit('error: %s' % e)
finally:
    ser.close()
