/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/keyboard.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
	assert(Keyboard_VirtualKeyFromHid(0x1a) == 'W');
	assert(Keyboard_VirtualKeyFromHid(0x27) == '0');
	assert(Keyboard_VirtualKeyFromHid(0x33) == 0xba); // Semicolon, key config punctuation
	assert(Keyboard_VirtualKeyFromHid(0x2e) == 0xbb); // Equals
	assert(Keyboard_VirtualKeyFromHid(0x64) == 0xe2); // ISO extra key
	assert(Keyboard_VirtualKeyFromHid(0x59) == 0x61); // Keypad 1
	assert(Keyboard_VirtualKeyFromHid(0x5d) == 0x65); // Keypad 5, distinct from digit 5
	assert(Keyboard_VirtualKeyFromHid(0x62) == 0x60); // Keypad 0
	assert(Keyboard_VirtualKeyFromHid(0x57) == 0x6b); // Keypad +
	assert(Keyboard_VirtualKeyFromHid(0x4c) == 0x2e); // Forward delete
	assert(Keyboard_VirtualKeyFromHid(0x68) == 0x7c); // F13
	assert(Keyboard_VirtualKeyFromHid(0xe0) == 0x11); // Left Control
	assert(Keyboard_VirtualKeyFromHid(0xe4) == 0x11); // Right Control
	assert(Keyboard_VirtualKeyFromHid(0) == 0);
	assert(Keyboard_VirtualKeyFromHid(0x100) == 0);
	puts("keyboard: ok");
	return 0;
}
