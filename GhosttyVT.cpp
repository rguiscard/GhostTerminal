/*
 * Copyright 2026, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * GhostTerminal - libghostty-vt wrapper.
 */


#include "GhosttyVT.h"

#include <stdio.h>
#include <string.h>

#include <Beep.h>
#include <Message.h>
#include <String.h>

#include "Shell.h"
#include "TermConst.h"
#include "TerminalBuffer.h"


// C trampolines. The userdata is the GhosttyVT instance (set via
// GHOSTTY_TERMINAL_OPT_USERDATA in Init()).

static void
onWritePty(GhosttyTerminal terminal, void* userdata, const uint8_t* data,
	size_t len)
{
	(void)terminal;
	((GhosttyVT*)userdata)->_OnWritePty(data, len);
}


static void
onBell(GhosttyTerminal terminal, void* userdata)
{
	(void)terminal;
	((GhosttyVT*)userdata)->_OnBell();
}


static void
onTitleChanged(GhosttyTerminal terminal, void* userdata)
{
	(void)terminal;
	((GhosttyVT*)userdata)->_OnTitleChanged();
}


GhosttyVT::GhosttyVT()
	:
	fTerminal(NULL),
	fLocker("GhosttyVT"),
	fShell(NULL),
	fBuffer(NULL)
{
}


GhosttyVT::~GhosttyVT()
{
	Free();
}


status_t
GhosttyVT::Init(int columns, int rows, int32 scrollbackLines, Shell* shell,
	TerminalBuffer* buffer)
{
	if (fTerminal != NULL)
		return B_ERROR;

	fShell = shell;
	fBuffer = buffer;

	GhosttyResult result = ghostty_terminal_new(NULL, &fTerminal,
		(uint16_t)columns, (uint16_t)rows);
	if (result != GHOSTTY_SUCCESS || fTerminal == NULL) {
		fTerminal = NULL;
		return B_NO_MEMORY;
	}

	_InstallCallbacks();

	if (scrollbackLines > 0) {
		size_t maxLines = (size_t)scrollbackLines;
		ghostty_terminal_set(fTerminal,
			GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &maxLines);
	}

	return B_OK;
}


void
GhosttyVT::Free()
{
	if (fTerminal != NULL) {
		ghostty_terminal_free(fTerminal);
		fTerminal = NULL;
	}
}


void
GhosttyVT::_InstallCallbacks()
{
	if (fTerminal == NULL)
		return;

	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_USERDATA, this);
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_WRITE_PTY,
		(const void*)onWritePty);
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_BELL,
		(const void*)onBell);
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED,
		(const void*)onTitleChanged);
}


void
GhosttyVT::Write(const uint8_t* data, size_t len)
{
	if (fTerminal == NULL || data == NULL || len == 0)
		return;

	ghostty_terminal_vt_write(fTerminal, data, len);
}


status_t
GhosttyVT::Resize(int columns, int rows)
{
	if (fTerminal == NULL)
		return B_NO_INIT;

	GhosttyResult result = ghostty_terminal_resize(fTerminal,
		(uint16_t)columns, (uint16_t)rows, 0, 0);
	return result == GHOSTTY_SUCCESS ? B_OK : B_ERROR;
}


void
GhosttyVT::SetColors(const rgb_color* palette, int32 paletteCount,
	rgb_color foreground, rgb_color background, rgb_color cursor)
{
	if (fTerminal == NULL)
		return;

	if (palette != NULL && paletteCount >= 256) {
		GhosttyColorRgb rgbPalette[256];
		for (int i = 0; i < 256; i++) {
			rgbPalette[i].r = palette[i].red;
			rgbPalette[i].g = palette[i].green;
			rgbPalette[i].b = palette[i].blue;
		}
		ghostty_terminal_set(fTerminal,
			GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, rgbPalette);
	}

	GhosttyColorRgb rgb;
	rgb.r = foreground.red; rgb.g = foreground.green; rgb.b = foreground.blue;
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND,
		&rgb);

	rgb.r = background.red; rgb.g = background.green; rgb.b = background.blue;
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND,
		&rgb);

	rgb.r = cursor.red; rgb.g = cursor.green; rgb.b = cursor.blue;
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_COLOR_CURSOR, &rgb);
}


void
GhosttyVT::SetCursorStyle(int32 style, bool blink)
{
	if (fTerminal == NULL)
		return;

	// TODO: map Terminal's cursor style enum to GhosttyCursorStyle.
	GhosttyCursorStyle cursorStyle = GHOSTTY_CURSOR_STYLE_BLOCK;
	switch (style) {
		case UNDERLINE_CURSOR:
			cursorStyle = GHOSTTY_CURSOR_STYLE_UNDERLINE;
			break;
		case IBEAM_CURSOR:
			cursorStyle = GHOSTTY_CURSOR_STYLE_BAR;
			break;
		default:
			break;
	}

	ghostty_terminal_set(fTerminal,
		GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_STYLE, &cursorStyle);
	ghostty_terminal_set(fTerminal,
		GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_BLINK, &blink);
}


int
GhosttyVT::Columns() const
{
	uint16_t cols = 0;
	if (fTerminal != NULL)
		ghostty_terminal_get(fTerminal, GHOSTTY_TERMINAL_DATA_COLS, &cols);
	return (int)cols;
}


int
GhosttyVT::Rows() const
{
	uint16_t rows = 0;
	if (fTerminal != NULL)
		ghostty_terminal_get(fTerminal, GHOSTTY_TERMINAL_DATA_ROWS, &rows);
	return (int)rows;
}


bool
GhosttyVT::IsAlternateScreenActive() const
{
	GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_PRIMARY;
	if (fTerminal != NULL)
		ghostty_terminal_get(fTerminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN,
			&screen);
	return screen == GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
}


void
GhosttyVT::GetTitle(BString& title) const
{
	title.SetTo("");
	if (fTerminal == NULL)
		return;

	GhosttyString value = { NULL, 0 };
	if (ghostty_terminal_get(fTerminal, GHOSTTY_TERMINAL_DATA_TITLE,
			&value) == GHOSTTY_SUCCESS && value.ptr != NULL) {
		title.SetTo((const char*)value.ptr, (int32)value.len);
	}
}


void
GhosttyVT::Lock()
{
	fLocker.Lock();
}


void
GhosttyVT::Unlock()
{
	fLocker.Unlock();
}


// Callbacks

void
GhosttyVT::_OnWritePty(const uint8_t* data, size_t len)
{
	if (fShell != NULL && data != NULL && len > 0)
		fShell->Write(data, len);
}


void
GhosttyVT::_OnBell()
{
	beep();
}


void
GhosttyVT::_OnTitleChanged()
{
	if (fBuffer == NULL)
		return;

	BString title;
	GetTitle(title);
	fBuffer->SetTitle(title.String());
}
