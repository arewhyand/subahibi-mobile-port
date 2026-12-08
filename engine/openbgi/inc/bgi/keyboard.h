/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_KEYBOARD_H_
#define BGI_KEYBOARD_H_

/* USB HID keyboard usage (page 0x07) to the engine's Windows virtual key.
 * A return value of zero means the key has no engine mapping. */
int Keyboard_VirtualKeyFromHid(unsigned int usage);

#endif
