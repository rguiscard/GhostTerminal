/*
 * Standalone key-encoding test for libghostty-vt (not part of the
 * GhostTerminal application build; not listed in the Makefile's SRCS).
 *
 * For each key event it prints two encodings side by side:
 *   old  - the reference legacy encoder that mirrors GhostTerminal's current
 *          DefaultState::KeyDown() / _BuildXtermPCFunctionKeySequence() /
 *          VTKeyTbl.c behavior (what Terminal sends today).
 *   new  - libghostty-vt's GhosttyKeyEncoder (legacy or Kitty, depending on
 *          the terminal's mode).
 * and marks whether they match.
 *
 * Build (on Haiku, it is C++):
 *
 *   g++ -I/boot/home/libghostty-build/usr/include \
 *       keytest.cpp \
 *       -L/boot/home/libghostty-build/usr/lib -lghostty-vt \
 *       -o keytest
 *
 * Run (loader must find libghostty-vt.so):
 *
 *   LIBRARY_PATH=/boot/home/libghostty-build/usr/lib ./keytest
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include <SupportDefs.h>

#include <ghostty/vt.h>


// Haiku key codes used by the reference encoder (from InterfaceDefs.h).
#define HK_HOME		0x01
#define HK_END		0x04
#define HK_INSERT	0x05
#define HK_BACKSPACE	0x08
#define HK_RETURN	0x0a
#define HK_PAGE_UP	0x0b
#define HK_FUNCTION_KEY	0x10
#define HK_LEFT_ARROW	0x1c
#define HK_RIGHT_ARROW	0x1d
#define HK_UP_ARROW	0x1e
#define HK_DOWN_ARROW	0x1f
#define HK_PAGE_DOWN	0x0c
#define HK_DELETE	0x7f
#define HK_K		0x0b
#define HK_L		0x0c

// Function key codes (VTkeymap.h).
#define HK_F1	0x02
#define HK_F2	0x03
#define HK_F3	0x04
#define HK_F4	0x05
#define HK_F5	0x06
#define HK_F6	0x07
#define HK_F7	0x08
#define HK_F8	0x09
#define HK_F9	0x0a
#define HK_F10	0x0b
#define HK_F11	0x0c
#define HK_F12	0x0d

// Modifier bits (InterfaceDefs.h).
#define HM_SHIFT	0x00000001
#define HM_CONTROL	0x00000004
#define HM_OPTION	0x00000040


struct KeyCase {
	const char*	name;
	GhosttyKey	key;
	GhosttyMods	mods;
	const char*	utf8;		// text the key produces (NULL = none)
	uint32_t	unshifted;	// unshifted codepoint (0 = unknown)
	const char*	produced;	// bytes Haiku's keymap produced (old fall-through)
	// Reference ("old") encoder inputs:
	int32		haikuByte;	// bytes[0] passed to KeyDown
	int32		haikuRawChar;	// "raw_char" field (unmodified char)
	int32		haikuKey;	// "key" field (function key code)
	int32		haikuMods;	// "modifiers" field
};


// --- reference implementation of Terminal's old key encoding -------------

static const char*
buildXtermPCFunctionKeySequence(char* dest, int destN, int32 modifiers,
	const char* prefix, char first, char last)
{
	uint8 ctrl = (modifiers & HM_CONTROL) != 0;
	uint8 alt = (modifiers & HM_OPTION) != 0;
	uint8 shift = (modifiers & HM_SHIFT) != 0;

	if (!(ctrl || alt || shift)) {
		if (last == '~')
			snprintf(dest, destN, "%s%c%c", prefix, first, last);
		else
			snprintf(dest, destN, "%s%c", prefix, last);
		return dest;
	}

	uint xtermModifiers = (ctrl + alt + shift) == 0
		? 0 : (ctrl << 2 | alt << 1 | shift) + 1;

	snprintf(dest, destN, "\033[%c;%u%c", first, xtermModifiers, last);
	return dest;
}


static void
legacyEncode(const KeyCase& c, const char* prefix, bool lnm,
	char* out, size_t outLen, size_t& outWritten)
{
	const char* toWrite = NULL;
	char outputBuffer[12];
	int32 mod = c.haikuMods;
	int32 rawChar = c.haikuRawChar;
	int32 key = c.haikuKey;

	switch (c.haikuByte) {
		case HK_RETURN:
			if (rawChar == HK_RETURN)
				toWrite = lnm ? "\r\n" : "\r";
			break;

		case HK_DELETE:
			toWrite = "\033[3~";
			break;

		case HK_BACKSPACE:
			if (!((mod & HM_CONTROL) && rawChar == 'h'))
				toWrite = "\177";
			break;

		case HK_LEFT_ARROW:
			if (rawChar == HK_LEFT_ARROW)
				toWrite = buildXtermPCFunctionKeySequence(outputBuffer,
					sizeof(outputBuffer), mod, prefix, '1', 'D');
			break;

		case HK_RIGHT_ARROW:
			if (rawChar == HK_RIGHT_ARROW)
				toWrite = buildXtermPCFunctionKeySequence(outputBuffer,
					sizeof(outputBuffer), mod, prefix, '1', 'C');
			break;

		case HK_UP_ARROW:
			if (rawChar == HK_UP_ARROW)
				toWrite = buildXtermPCFunctionKeySequence(outputBuffer,
					sizeof(outputBuffer), mod, prefix, '1', 'A');
			break;

		case HK_DOWN_ARROW:
			if (rawChar == HK_DOWN_ARROW)
				toWrite = buildXtermPCFunctionKeySequence(outputBuffer,
					sizeof(outputBuffer), mod, prefix, '1', 'B');
			break;

		case HK_INSERT:
			if (rawChar == HK_INSERT)
				toWrite = "\033[2~";
			break;

		case HK_HOME:
			if (rawChar == HK_HOME)
				toWrite = buildXtermPCFunctionKeySequence(outputBuffer,
					sizeof(outputBuffer), mod, prefix, '1', 'H');
			break;

		case HK_END:
			if (rawChar == HK_END)
				toWrite = buildXtermPCFunctionKeySequence(outputBuffer,
					sizeof(outputBuffer), mod, prefix, '1', 'F');
			break;

		case HK_PAGE_UP:
			if (rawChar == HK_PAGE_UP)
				toWrite = "\033[5~";
			break;

		case HK_PAGE_DOWN:
			if (rawChar == HK_PAGE_DOWN)
				toWrite = "\033[6~";
			break;

		case HK_FUNCTION_KEY: {
			static const int codes[] = { HK_F1, HK_F2, HK_F3, HK_F4,
				HK_F5, HK_F6, HK_F7, HK_F8, HK_F9, HK_F10, HK_F11,
				HK_F12 };
			static const char* seqs[] = { "\033OP", "\033OQ", "\033OR",
				"\033OS", "\033[15~", "\033[17~", "\033[18~", "\033[19~",
				"\033[20~", "\033[21~", "\033[23~", "\033[24~" };
			for (int i = 0; i < 12; i++) {
				if (key == codes[i]) {
					toWrite = seqs[i];
					break;
				}
			}
			break;
		}
	}

	if (toWrite != NULL) {
		outWritten = strlen(toWrite);
		if (outWritten > outLen)
			outWritten = outLen;
		memcpy(out, toWrite, outWritten);
	} else {
		// fall through: write the bytes the key produced
		size_t len = c.produced != NULL ? strlen(c.produced) : 0;
		if (len > outLen)
			len = outLen;
		memcpy(out, c.produced, len);
		outWritten = len;
	}
}


// --- output helpers ------------------------------------------------------

static void
printHex(const uint8_t* data, size_t len)
{
	if (len == 0) {
		printf("(none)");
		return;
	}
	for (size_t i = 0; i < len; i++)
		printf("%02x ", data[i]);
}


static void
runCase(GhosttyTerminal terminal, GhosttyKeyEncoder encoder,
	GhosttyKeyEvent event, const KeyCase& c, bool appCursor, bool lnm)
{
	ghostty_key_encoder_set_from_terminal(encoder, terminal);

	ghostty_key_event_set_action(event, GHOSTTY_KEY_ACTION_PRESS);
	ghostty_key_event_set_key(event, c.key);
	ghostty_key_event_set_mods(event, c.mods);
	size_t utf8Len = c.utf8 != NULL ? strlen(c.utf8) : 0;
	GhosttyString utf8;
	utf8.ptr = (const uint8_t*)c.utf8;
	utf8.len = utf8Len;
	ghostty_key_event_set_utf8(event, utf8);
	ghostty_key_event_set_unshifted_codepoint(event, c.unshifted);

	uint8_t newBuf[128];
	size_t newWritten = 0;
	GhosttyResult result = ghostty_key_encoder_encode(encoder, event,
		newBuf, sizeof(newBuf), &newWritten);
	if (result == GHOSTTY_OUT_OF_SPACE) {
		uint8_t* big = new uint8_t[newWritten];
		result = ghostty_key_encoder_encode(encoder, event, big, newWritten,
			&newWritten);
		memcpy(newBuf, big, newWritten < sizeof(newBuf) ? newWritten
			: sizeof(newBuf));
		delete[] big;
	}
	if (result != GHOSTTY_SUCCESS)
		newWritten = 0;

	char oldBuf[128];
	size_t oldWritten = 0;
	legacyEncode(c, appCursor ? "\033O" : "\033[", lnm, oldBuf,
		sizeof(oldBuf), oldWritten);

	bool same = oldWritten == newWritten
		&& memcmp(oldBuf, newBuf, oldWritten) == 0;

	printf("%-20s old: ", c.name);
	printHex((const uint8_t*)oldBuf, oldWritten);
	printf("  new: ");
	printHex(newBuf, newWritten);
	printf("  %s\n", same ? "ok" : "DIFF");
}


static void
runTable(GhosttyTerminal terminal, GhosttyKeyEncoder encoder,
	GhosttyKeyEvent event, const char* title, bool appCursor, bool lnm)
{
	printf("=== %s ===\n", title);

	static const KeyCase cases[] = {
		// name, ghostty key, ghostty mods, utf8, unshifted, produced, bytes[0], raw_char, key, haiku mods
		{ "a",              GHOSTTY_KEY_A,           0, "a", 'a', "a",
			'a', 'a', 0, 0 },
		{ "A (shift)",      GHOSTTY_KEY_A,           GHOSTTY_MODS_SHIFT, "A", 'a', "A",
			'A', 'a', 0, HM_SHIFT },
		{ "Ctrl+a",         GHOSTTY_KEY_A,           GHOSTTY_MODS_CTRL, "a", 'a', "\x01",
			0x01, 'a', 0, HM_CONTROL },
		{ "Ctrl+Shift+a",   GHOSTTY_KEY_A,           GHOSTTY_MODS_CTRL | GHOSTTY_MODS_SHIFT, "A", 'a', "\x01",
			0x01, 'a', 0, HM_CONTROL | HM_SHIFT },
		{ "Alt+a",          GHOSTTY_KEY_A,           GHOSTTY_MODS_ALT, "a", 'a', "a",
			'a', 'a', 0, HM_OPTION },
		{ "1",              GHOSTTY_KEY_DIGIT_1,     0, "1", '1', "1",
			'1', '1', 0, 0 },
		{ "Space",          GHOSTTY_KEY_SPACE,       0, " ", ' ', " ",
			' ', ' ', 0, 0 },
		{ "Shift+Space",    GHOSTTY_KEY_SPACE,       GHOSTTY_MODS_SHIFT, " ", ' ', " ",
			' ', ' ', 0, HM_SHIFT },
		{ "Return",         GHOSTTY_KEY_ENTER,       0, "\r", 0, "\r",
			0x0d, HK_RETURN, 0, 0 },
		{ "Shift+Return",   GHOSTTY_KEY_ENTER,       GHOSTTY_MODS_SHIFT, "\r", 0, "\r",
			0x0d, HK_RETURN, 0, HM_SHIFT },
		{ "Ctrl+Return",    GHOSTTY_KEY_ENTER,       GHOSTTY_MODS_CTRL, "\r", 0, "\r",
			0x0d, HK_RETURN, 0, HM_CONTROL },
		{ "Tab",            GHOSTTY_KEY_TAB,         0, "\t", 0, "\t",
			0x09, 0x09, 0, 0 },
		{ "Backspace",      GHOSTTY_KEY_BACKSPACE,   0, NULL, 0, "\x08",
			HK_BACKSPACE, HK_BACKSPACE, 0, 0 },
		{ "Delete",         GHOSTTY_KEY_DELETE,      0, NULL, 0, "\x7f",
			HK_DELETE, HK_DELETE, 0, 0 },
		{ "Escape",         GHOSTTY_KEY_ESCAPE,      0, "\x1b", 0, "\x1b",
			0x1b, 0x1b, 0, 0 },
		{ "Insert",         GHOSTTY_KEY_INSERT,      0, NULL, 0, "\x05",
			HK_INSERT, HK_INSERT, 0, 0 },
		{ "Home",           GHOSTTY_KEY_HOME,        0, NULL, 0, "\x01",
			HK_HOME, HK_HOME, 0, 0 },
		{ "End",            GHOSTTY_KEY_END,         0, NULL, 0, "\x04",
			HK_END, HK_END, 0, 0 },
		{ "PageUp",         GHOSTTY_KEY_PAGE_UP,     0, NULL, 0, "\x0b",
			HK_PAGE_UP, HK_PAGE_UP, 0, 0 },
		{ "PageDown",       GHOSTTY_KEY_PAGE_DOWN,   0, NULL, 0, "\x0c",
			HK_PAGE_DOWN, HK_PAGE_DOWN, 0, 0 },
		{ "Ctrl+k (PgUp byte)", GHOSTTY_KEY_K,       GHOSTTY_MODS_CTRL, "k", 'k', "\x0b",
			0x0b, 'k', 0, HM_CONTROL },
		{ "Ctrl+l (PgDn byte)", GHOSTTY_KEY_L,       GHOSTTY_MODS_CTRL, "l", 'l', "\x0c",
			0x0c, 'l', 0, HM_CONTROL },
		{ "Up",             GHOSTTY_KEY_ARROW_UP,    0, NULL, 0, "\x1e",
			HK_UP_ARROW, HK_UP_ARROW, 0, 0 },
		{ "Down",           GHOSTTY_KEY_ARROW_DOWN,  0, NULL, 0, "\x1f",
			HK_DOWN_ARROW, HK_DOWN_ARROW, 0, 0 },
		{ "Left",           GHOSTTY_KEY_ARROW_LEFT,  0, NULL, 0, "\x1c",
			HK_LEFT_ARROW, HK_LEFT_ARROW, 0, 0 },
		{ "Right",          GHOSTTY_KEY_ARROW_RIGHT, 0, NULL, 0, "\x1d",
			HK_RIGHT_ARROW, HK_RIGHT_ARROW, 0, 0 },
		{ "Ctrl+Up",        GHOSTTY_KEY_ARROW_UP,    GHOSTTY_MODS_CTRL, NULL, 0, "\x1e",
			HK_UP_ARROW, HK_UP_ARROW, 0, HM_CONTROL },
		{ "Shift+Up",       GHOSTTY_KEY_ARROW_UP,    GHOSTTY_MODS_SHIFT, NULL, 0, "\x1e",
			HK_UP_ARROW, HK_UP_ARROW, 0, HM_SHIFT },
		{ "Alt+Up",         GHOSTTY_KEY_ARROW_UP,    GHOSTTY_MODS_ALT, NULL, 0, "\x1e",
			HK_UP_ARROW, HK_UP_ARROW, 0, HM_OPTION },
		{ "Ctrl+Right",     GHOSTTY_KEY_ARROW_RIGHT, GHOSTTY_MODS_CTRL, NULL, 0, "\x1d",
			HK_RIGHT_ARROW, HK_RIGHT_ARROW, 0, HM_CONTROL },
		{ "F1",             GHOSTTY_KEY_F1,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F1, 0 },
		{ "F2",             GHOSTTY_KEY_F2,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F2, 0 },
		{ "F3",             GHOSTTY_KEY_F3,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F3, 0 },
		{ "F4",             GHOSTTY_KEY_F4,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F4, 0 },
		{ "F5",             GHOSTTY_KEY_F5,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F5, 0 },
		{ "F6",             GHOSTTY_KEY_F6,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F6, 0 },
		{ "F7",             GHOSTTY_KEY_F7,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F7, 0 },
		{ "F8",             GHOSTTY_KEY_F8,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F8, 0 },
		{ "F9",             GHOSTTY_KEY_F9,          0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F9, 0 },
		{ "F10",            GHOSTTY_KEY_F10,         0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F10, 0 },
		{ "F11",            GHOSTTY_KEY_F11,         0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F11, 0 },
		{ "F12",            GHOSTTY_KEY_F12,         0, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F12, 0 },
		{ "Shift+F1",       GHOSTTY_KEY_F1,          GHOSTTY_MODS_SHIFT, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F1, HM_SHIFT },
		{ "Ctrl+F1",        GHOSTTY_KEY_F1,          GHOSTTY_MODS_CTRL, NULL, 0, "\x10",
			HK_FUNCTION_KEY, HK_FUNCTION_KEY, HK_F1, HM_CONTROL },
		{ "e-acute (UTF-8)", GHOSTTY_KEY_UNIDENTIFIED, 0, "\xc3\xa9", 0, "\xc3\xa9",
			0xc3, 0xc3, 0, 0 },
	};

	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		runCase(terminal, encoder, event, cases[i], appCursor, lnm);

	printf("\n");
}


int
main(void)
{
	GhosttyTerminal terminal = NULL;
	GhosttyKeyEncoder encoder = NULL;
	GhosttyKeyEvent event = NULL;

	if (ghostty_terminal_new(NULL, &terminal, 80, 24) != GHOSTTY_SUCCESS) {
		fprintf(stderr, "ghostty_terminal_new failed\n");
		return 1;
	}
	if (ghostty_key_encoder_new(NULL, &encoder) != GHOSTTY_SUCCESS) {
		fprintf(stderr, "ghostty_key_encoder_new failed\n");
		return 1;
	}
	if (ghostty_key_event_new(NULL, &event) != GHOSTTY_SUCCESS) {
		fprintf(stderr, "ghostty_key_event_new failed\n");
		return 1;
	}

	// Default: no program has enabled Kitty keyboard protocol.
	runTable(terminal, encoder, event, "legacy (no modes)", false, false);

	// Application cursor keys (DECCKM): vim/less set this.
	const char* appCursor = "\x1b[?1h";
	ghostty_terminal_vt_write(terminal, (const uint8_t*)appCursor,
		strlen(appCursor));
	runTable(terminal, encoder, event,
		"legacy (application cursor keys)", true, false);

	// Linefeed/newline mode (LNM): Enter sends CR LF.
	const char* lnm = "\x1b[?1l\x1b[20h";
	ghostty_terminal_vt_write(terminal, (const uint8_t*)lnm, strlen(lnm));
	runTable(terminal, encoder, event,
		"legacy (LNM, Enter -> CR LF)", false, true);

	// Kitty keyboard protocol: disambiguate escape codes.
	const char* kitty = "\x1b[20l\x1b[>1u";
	ghostty_terminal_vt_write(terminal, (const uint8_t*)kitty,
		strlen(kitty));
	runTable(terminal, encoder, event,
		"kitty (DISAMBIGUATE_ESCAPE_CODES)", false, false);

	// Kitty keyboard protocol: all flags (events, alternates, ...).
	const char* kittyAll = "\x1b[>31u";
	ghostty_terminal_vt_write(terminal, (const uint8_t*)kittyAll,
		strlen(kittyAll));
	runTable(terminal, encoder, event, "kitty (all flags)", false, false);

	ghostty_key_event_free(event);
	ghostty_key_encoder_free(encoder);
	ghostty_terminal_free(terminal);
	return 0;
}
