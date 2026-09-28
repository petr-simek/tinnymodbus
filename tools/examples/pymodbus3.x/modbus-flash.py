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
  modbus-flash.py (Flash intel-hex firmware over modbus, finds the bootloader baud rate)
"""

import sys
import time

import serial

import tinny

p = tinny.parser('Flash a satellite: main app -> bootloader -> pages -> main app -> verify.', idslave=False)
p.add_argument('idslave', type=lambda s: int(s, 0), help='modbus slave address')
p.add_argument('hexfile', help='intel hex file (main_<variant>.hex)')
args = tinny.finish(tinny.add_port(p).parse_args())

PAGE = 32
BOOT_END = 0x1C00  # bootloader, never written


def load_hex(path):
    image = bytearray()
    for line in open(path):
        line = line.strip()
        if not line.startswith(':'):
            continue
        rec = bytes.fromhex(line[1:])
        count, addr, rtype = rec[0], rec[1] << 8 | rec[2], rec[3]
        if rtype == 0x01:
            break
        if rtype == 0x00:
            if addr + count > len(image):
                image.extend(b'\xff' * (addr + count - len(image)))
            image[addr:addr + count] = rec[4:4 + count]
    if len(image) > BOOT_END:
        sys.exit('%s: %d bytes would overwrite the bootloader at 0x%04X' % (path, len(image), BOOT_END))
    return image


image = load_hex(args.hexfile)
dev = args.idslave
print('%s: %d bytes, %d pages' % (args.hexfile, len(image), (len(image) + PAGE - 1) // PAGE))

# 1) main app -> bootloader (no answer: it may already sit in the bootloader)
client = tinny.connect(args.port, timeout=0.5, retries=0)
try:
    print('main app %s, switching to bootloader' % tinny.version(client, dev))
    tinny.write(client, dev, 0x0000, 0x0001)
except tinny.TinnyError:
    print('main app does not answer, looking for the bootloader')
client.close()
time.sleep(0.5)

# 2) find the baud rate the bootloader answers at
baud = tinny.find_boot_baud(args.port, dev)
if baud is None:
    sys.exit('bootloader of slave %d does not answer' % dev)

# 3) pages: non standard 0x10 without byte count, answered by an 8 byte echo
ser = serial.Serial(args.port, baud, timeout=0.5)
frame, crc16 = tinny.frame, tinny.crc16


def transfer(request, answer_len, tries=5):
    for attempt in range(tries):
        ser.reset_input_buffer()
        ser.write(request)
        answer = ser.read(answer_len)
        if len(answer) == answer_len and crc16(answer[:-2]) == (answer[-2] | answer[-1] << 8):
            return answer, attempt
    return None, tries


start, retries = time.time(), 0
offset = 0
while offset < len(image):
    page = bytes(image[offset:offset + PAGE]).ljust(PAGE, b'\xff')
    request = frame([dev, 0x10, offset >> 8, offset & 0xFF, 0x00, PAGE // 2] + list(page))
    answer, attempts = transfer(request, 8)
    retries += attempts
    if answer is None or answer[:6] != request[:6]:
        # the RC oscillator drifted: continue at the next working baud rate
        ser.close()
        candidates = tinny.boot_bauds()
        nxt = candidates.index(baud) + 1 if baud in candidates else len(candidates)
        print('\npage 0x%04X failed at %d baud' % (offset, baud))
        baud = tinny.find_boot_baud(args.port, dev, start=nxt)
        if baud is None:
            sys.exit('page 0x%04X failed, the satellite stays in the bootloader - run again' % offset)
        ser = serial.Serial(args.port, baud, timeout=0.5)
        continue
    offset += PAGE
    print('\rflashing %3d%%' % (100 * min(offset, len(image)) // len(image)), end='', flush=True)
print('\r%d bytes written in %.1f s (%d retries, %d baud)' % (len(image), time.time() - start, retries, baud))

# 4) bootloader -> main app
answer, _ = transfer(frame([dev, 0x06, 0x00, 0x00, 0x00, 0x00]), 8)
ser.close()
if answer is None:
    print('warning: no answer to the switch to main app')
time.sleep(1.0)

# 5) verify
client = tinny.connect(args.port, timeout=0.5, retries=3)
try:
    vers = tinny.version(client, dev)
    try:
        variant = tinny.VARIANTS.get(tinny.read_input(client, dev, tinny.REG_DATA)[0] >> 8, '?')
    except tinny.TinnyError:
        variant = 'no variant register'
    print('OK: slave %d runs version %s, %s' % (dev, vers, variant))
except tinny.TinnyError as e:
    sys.exit('main app does not answer after the flash: %s' % e)
finally:
    client.close()
