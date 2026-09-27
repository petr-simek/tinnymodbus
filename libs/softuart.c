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

  softuart.c (bootloader software UART, 8 MHz, cycle counted)

  Runs at the full 8 MHz: a bit is 833 cycles, the delay loops have 4 cycle
  granularity (0.5 %) and both levels take the same number of cycles.
  softuart_rx() returns right after sampling bit 7, which leaves 1.5 bit times
  for processing before the start edge of the next byte.
  Interrupts must be disabled (the bootloader never enables them).

*/

#include <util/delay.h>

#include "softuart.h"

/*
 * receive data frame
 */
uint8_t softuart_rx(void)
{
    uint8_t c;

    PORTB &= ~(1 << PORTB3);  // nRE low (read mode, MAX485)

    PORTB &= ~(1 << UART_RX);
    DDRB  &= ~(1 << UART_RX);

    __asm volatile
    (
      // the previous byte returned after bit 7: wait for the stop bit (line high)
      "1:  sbis  %[pin], %[rx]          \n\t"
      "    rjmp  1b                     \n\t"
      // wait for the start edge (3 cycle loop)
      "2:  sbic  %[pin], %[rx]          \n\t"
      "    rjmp  2b                     \n\t"
      // 1.5 bit to the middle of bit 0
      "    ldi   r18, 8                 \n\t"
      "    ldi   r26, lo8(%[d15])       \n\t"
      "    ldi   r27, hi8(%[d15])       \n\t"
      "3:  sbiw  r26, 1                 \n\t"
      "    brne  3b                     \n\t"
      // sample: same cycles for 0 and 1
      "4:  in    __tmp_reg__, %[pin]    \n\t"
      "    bst   __tmp_reg__, %[rx]     \n\t"
      "    lsr   %[c]                   \n\t"
      "    bld   %[c], 7                \n\t"
      "    dec   r18                    \n\t"
      "    breq  6f                     \n\t"
      "    ldi   r26, lo8(%[dbit])      \n\t"
      "    ldi   r27, hi8(%[dbit])      \n\t"
      "5:  sbiw  r26, 1                 \n\t"
      "    brne  5b                     \n\t"
      "    rjmp  4b                     \n\t"
      "6:                               \n\t"
      : [c]    "=&r" (c)
      : [pin]  "I" (_SFR_IO_ADDR(PINB)),
        [rx]   "I" (UART_RX),
        [d15]  "i" (SU_D15),
        [dbit] "i" (SU_DBIT)
      : "r18", "r26", "r27"
    );

    return c;
}

/*
 * send data frame (start bit, 8 data bits, stop bit)
 */
void softuart_tx(uint8_t c)
{
    PORTB |= 1 << PORTB3;  // DE high (tx mode, MAX485)

    PORTB |= 1 << UART_TX;
    DDRB  |= 1 << UART_TX;

    // 10 bit frame LSB first: start 0, data, stop 1
    uint16_t frame = ( (uint16_t) c << 1 ) | 0x200;

    __asm volatile
    (
      "    in    __tmp_reg__, %[port]   \n\t"
      "    ldi   r18, 10                \n\t"
      "1:  bst   %A[f], 0               \n\t"
      "    bld   __tmp_reg__, %[tx]     \n\t"
      "    out   %[port], __tmp_reg__   \n\t"
      "    lsr   %B[f]                  \n\t"
      "    ror   %A[f]                  \n\t"
      "    ldi   r26, lo8(%[dbit])      \n\t"
      "    ldi   r27, hi8(%[dbit])      \n\t"
      "2:  sbiw  r26, 1                 \n\t"
      "    brne  2b                     \n\t"
      "    dec   r18                    \n\t"
      "    brne  1b                     \n\t"
      : [f]    "+r" (frame)
      : [port] "I" (_SFR_IO_ADDR(PORTB)),
        [tx]   "I" (UART_TX),
        [dbit] "i" (SU_DBIT)
      : "r18", "r26", "r27"
    );
}

/*
 * send array
 */
void softuart_tx_array(const uint8_t *array, uint8_t len)
{
    // softuart_rx() returns before the stop bit of the master: let the line turn around
    _delay_ms( 1 );

    while (len != 0 )
    {
        softuart_tx(*array++);
        len--;
    }
}
