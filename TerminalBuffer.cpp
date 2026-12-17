/*
 * Copyright 2013-2023, Haiku, Inc. All rights reserved.
 * Copyright 2008, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Ingo Weinhold, ingo_weinhold@gmx.de
 *		Simon South, simon@simonsouth.net
 *		Siarzhuk Zharski, zharik@gmx.li
 */

#include "TerminalBuffer.h"

#include <algorithm>

#include <Message.h>

#include "Colors.h"
#include "GhosttyVT.h"
#include "TermApp.h"
#include "TermConst.h"


// #pragma mark - public methods


TerminalBuffer::TerminalBuffer()
	:
	BLocker("terminal buffer"),
	fEncoding(M_UTF8),
	fColorsPalette(NULL),
	fListenerValid(false),
	fMode(MODE_INTERPRET_META_KEY | MODE_META_KEY_SENDS_ESCAPE | MODE_CURSOR_BLINKING),
	fCursorStyle(BLOCK_CURSOR),
	fGhostty(NULL)
{
}


TerminalBuffer::~TerminalBuffer()
{
	delete[] fColorsPalette;
}


status_t
TerminalBuffer::Init(int32 width, int32 height, int32 historySize)
{
	if (BLocker::InitCheck() < 0)
		return BLocker::InitCheck();

	fColorsPalette = new(std::nothrow) rgb_color[kTermColorCount];
	if (fColorsPalette == NULL)
		return B_NO_MEMORY;

	for (uint i = 0; i < kTermColorCount; i++)
		fColorsPalette[i] = TermApp::DefaultPalette()[i];

	return BasicTerminalBuffer::Init(width, height, historySize);
}


void
TerminalBuffer::SetListener(BMessenger listener)
{
	fListener = listener;
	fListenerValid = true;
}


void
TerminalBuffer::UnsetListener()
{
	fListenerValid = false;
}


void
TerminalBuffer::SetGhosttyVT(GhosttyVT* ghostty)
{
	fGhostty = ghostty;
}


int
TerminalBuffer::Encoding() const
{
	return fEncoding;
}


bool
TerminalBuffer::IsMode(uint32 mode) const
{
	// Preference bits always live in fMode (they are set by the view, not
	// by the terminal).
	uint32 prefBits = mode & (MODE_INTERPRET_META_KEY
		| MODE_META_KEY_SENDS_ESCAPE);
	if ((fMode & prefBits) != 0)
		return true;

	if (fGhostty == NULL)
		return (fMode & mode) != 0;

	bool result = false;
	if ((mode & MODE_BRACKETED_PASTE) != 0)
		result = result || fGhostty->GetMode(GHOSTTY_MODE_BRACKETED_PASTE);
	if ((mode & MODE_CURSOR_BLINKING) != 0)
		result = result || (fMode & MODE_CURSOR_BLINKING) != 0
			|| fGhostty->GetMode(GHOSTTY_MODE_CURSOR_BLINKING);
	if ((mode & MODE_CURSOR_HIDDEN) != 0)
		result = result || !fGhostty->GetMode(GHOSTTY_MODE_CURSOR_VISIBLE);
	if ((mode & MODE_APPLICATION_CURSOR_KEYS) != 0)
		result = result || fGhostty->GetMode(GHOSTTY_MODE_CURSOR_KEYS);
	if ((mode & MODE_LINEFEED_NEWLINE) != 0)
		result = result || fGhostty->GetMode(GHOSTTY_MODE_LINEFEED);
	if ((mode & MODE_ALTERNATE_SCROLL) != 0)
		result = result || (fMode & MODE_ALTERNATE_SCROLL) != 0
			|| fGhostty->GetMode(GHOSTTY_MODE_MOUSE_ALTERNATE_SCROLL);

	return result;
}


void
TerminalBuffer::SetMode(uint32 mode)
{
	fMode |= mode;
	if (fListenerValid && (mode & MODE_CURSOR_BLINKING) != 0)
		fListener.SendMessage(MSG_SET_CURSOR_STYLE);
}


void
TerminalBuffer::ResetMode(uint32 mode)
{
	fMode &= ~mode;
	if (fListenerValid && (mode & MODE_CURSOR_BLINKING) != 0)
		fListener.SendMessage(MSG_SET_CURSOR_STYLE);
}


void
TerminalBuffer::SetEncoding(int encoding)
{
	fEncoding = encoding;
}


bool
TerminalBuffer::IsMouseMode(MouseMode mouseMode) const
{
	if (fGhostty == NULL)
		return mouseMode == MOUSE_MODE_OFF;

	switch (mouseMode) {
		case MOUSE_MODE_OFF:
			return !fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_X10)
				&& !fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_NORMAL)
				&& !fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_BUTTON)
				&& !fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_ANY);
		case MOUSE_MODE_X10:
			return fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_X10);
		case MOUSE_MODE_NORMAL:
			return fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_NORMAL);
		case MOUSE_MODE_BUTTON_EVENT:
			return fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_BUTTON);
		case MOUSE_MODE_ANY_EVENT:
			return fGhostty->GetMode(GHOSTTY_MODE_MOUSE_EVENT_ANY);
		default:
			return false;
	}
}


bool
TerminalBuffer::IsMouseProtocol(MouseProtocol mouseProtocol) const
{
	if (fGhostty == NULL)
		return mouseProtocol == MOUSE_PROTOCOL_X10;

	switch (mouseProtocol) {
		case MOUSE_PROTOCOL_X10:
			return !fGhostty->GetMode(GHOSTTY_MODE_MOUSE_FORMAT_UTF8)
				&& !fGhostty->GetMode(GHOSTTY_MODE_MOUSE_FORMAT_SGR);
		case MOUSE_PROTOCOL_UTF8:
			return fGhostty->GetMode(GHOSTTY_MODE_MOUSE_FORMAT_UTF8);
		case MOUSE_PROTOCOL_SGR:
			return fGhostty->GetMode(GHOSTTY_MODE_MOUSE_FORMAT_SGR);
		default:
			return false;
	}
}


bool
TerminalBuffer::IsAlternateScreenActive() const
{
	if (fGhostty != NULL)
		return fGhostty->IsAlternateScreenActive();

	return BasicTerminalBuffer::IsAlternateScreenActive();
}


bool
TerminalBuffer::IsScreenReverseVideoMode()
{
	if (fGhostty != NULL)
		return fGhostty->GetMode(GHOSTTY_MODE_REVERSE_COLORS);

	return BasicTerminalBuffer::IsScreenReverseVideoMode();
}


void
TerminalBuffer::SetTitle(const char* title)
{
	if (fListenerValid) {
		BMessage message(MSG_SET_TERMINAL_TITLE);
		message.AddString("title", title);
		fListener.SendMessage(&message);
	}
}


void
TerminalBuffer::SetCursorStyle(int32 style)
{
	fCursorStyle = style;
}


int32
TerminalBuffer::CursorStyle() const
{
	if (fGhostty != NULL)
		return fGhostty->CursorStyle();

	return fCursorStyle;
}


void
TerminalBuffer::SetPaletteColor(uint8 index, rgb_color color)
{
	fColorsPalette[index] = color;
}


void
TerminalBuffer::NotifyQuit(int32 reason)
{
	if (fListenerValid) {
		BMessage message(MSG_QUIT_TERMNAL);
		message.AddInt32("reason", reason);
		fListener.SendMessage(&message);
	}
}


void
TerminalBuffer::NotifyListener()
{
	if (fListenerValid)
		fListener.SendMessage(MSG_TERMINAL_BUFFER_CHANGED);
}


void
TerminalBuffer::NotifyBufferChanged()
{
	NotifyListener();
}


status_t
TerminalBuffer::ResizeTo(int32 width, int32 height)
{
	return ResizeTo(width, height, HistoryCapacity());
}


status_t
TerminalBuffer::ResizeTo(int32 width, int32 height, int32 historyCapacity)
{
	return BasicTerminalBuffer::ResizeTo(width, height, historyCapacity);
}
