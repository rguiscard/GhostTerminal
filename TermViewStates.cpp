/*
 * Copyright 2001-2015, Haiku, Inc.
 * Copyright 2003-2004 Kian Duffy, myob@users.sourceforge.net
 * Parts Copyright 1998-1999 Kazuho Okui and Takashi Murai.
 * All rights reserved. Distributed under the terms of the MIT license.
 *
 * Authors:
 *		Stefano Ceccherini, stefano.ceccherini@gmail.com
 *		Kian Duffy, myob@users.sourceforge.net
 *		Y.Hayakawa, hida@sawada.riec.tohoku.ac.jp
 *		Simon South, simon@simonsouth.net
 *		Ingo Weinhold, ingo_weinhold@gmx.de
 *		Clemens Zeidler, haiku@Clemens-Zeidler.de
 *		Siarzhuk Zharski, zharik@gmx.li
 */


#include "TermViewStates.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <Catalog.h>
#include <Clipboard.h>
#include <Cursor.h>
#include <FindDirectory.h>
#include <LayoutBuilder.h>
#include <MessageRunner.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <ScrollBar.h>
#include <UTF8.h>
#include <Window.h>

#include <Array.h>

#include "ActiveProcessInfo.h"
#include "GhosttyVT.h"
#include "Shell.h"
#include "TermConst.h"
#include "TerminalBuffer.h"
#include "VTkeymap.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Terminal TermView"


static const uint32 kAutoScroll = 'AScr';

static const uint32 kMessageOpenLink = 'OLnk';
static const uint32 kMessageCopyLink = 'CLnk';
static const uint32 kMessageCopyAbsolutePath = 'CAbs';
static const uint32 kMessageMenuClosed = 'MClo';


static const char* const kKnownURLProtocols = "http:https:ftp:mailto";


// #pragma mark - State


TermView::State::State(TermView* view)
	:
	fView(view)
{
}


TermView::State::~State()
{
}


void
TermView::State::Entered()
{
}


void
TermView::State::Exited()
{
}


bool
TermView::State::MessageReceived(BMessage* message)
{
	return false;
}


void
TermView::State::ModifiersChanged(int32 oldModifiers, int32 modifiers)
{
}


void
TermView::State::KeyDown(const char* bytes, int32 numBytes)
{
}


void
TermView::State::MouseDown(BPoint where, int32 buttons, int32 modifiers)
{
}


void
TermView::State::MouseMoved(BPoint where, uint32 transit,
	const BMessage* message, int32 modifiers)
{
}


void
TermView::State::MouseUp(BPoint where, int32 buttons)
{
}


void
TermView::State::WindowActivated(bool active)
{
}


void
TermView::State::VisibleTextBufferChanged()
{
}


// #pragma mark - StandardBaseState


TermView::StandardBaseState::StandardBaseState(TermView* view)
	:
	State(view)
{
}


bool
TermView::StandardBaseState::_StandardMouseMoved(BPoint where, int32 modifiers)
{
	if (!fView->TextBuffer()->IsMouseMotionTracking())
		return false;

	fView->_SendMouseEvent(where, fView->fMouseButtons, modifiers, true,
		false);
	return true;
}


// #pragma mark - DefaultState


TermView::DefaultState::DefaultState(TermView* view)
	:
	StandardBaseState(view)
{
}


void
TermView::DefaultState::ModifiersChanged(int32 oldModifiers, int32 modifiers)
{
	_CheckEnterHyperLinkState(modifiers);
}


// Maps a Haiku key message to a GhosttyKey. `bytes`/`numBytes` is what the
// keymap produced (the produced character or a Haiku key code), `rawChar` is
// the unmodified character, `key` is the Haiku key code (used for function
// keys).
static GhosttyKey
_HaikuKeyToGhosttyKey(int32 key, const char* bytes, int32 numBytes,
	int32 rawChar)
{
	if (numBytes != 1)
		return GHOSTTY_KEY_UNIDENTIFIED;

	switch (*bytes) {
		case B_RETURN:
			if (rawChar == B_RETURN)
				return GHOSTTY_KEY_ENTER;
			break;
		case B_DELETE:
			return GHOSTTY_KEY_DELETE;
		case B_BACKSPACE:
			return GHOSTTY_KEY_BACKSPACE;
		case B_LEFT_ARROW:
			if (rawChar == B_LEFT_ARROW)
				return GHOSTTY_KEY_ARROW_LEFT;
			break;
		case B_RIGHT_ARROW:
			if (rawChar == B_RIGHT_ARROW)
				return GHOSTTY_KEY_ARROW_RIGHT;
			break;
		case B_UP_ARROW:
			if (rawChar == B_UP_ARROW)
				return GHOSTTY_KEY_ARROW_UP;
			break;
		case B_DOWN_ARROW:
			if (rawChar == B_DOWN_ARROW)
				return GHOSTTY_KEY_ARROW_DOWN;
			break;
		case B_INSERT:
			if (rawChar == B_INSERT)
				return GHOSTTY_KEY_INSERT;
			break;
		case B_HOME:
			if (rawChar == B_HOME)
				return GHOSTTY_KEY_HOME;
			break;
		case B_END:
			if (rawChar == B_END)
				return GHOSTTY_KEY_END;
			break;
		case B_PAGE_UP:
			if (rawChar == B_PAGE_UP)
				return GHOSTTY_KEY_PAGE_UP;
			break;
		case B_PAGE_DOWN:
			if (rawChar == B_PAGE_DOWN)
				return GHOSTTY_KEY_PAGE_DOWN;
			break;
		case B_FUNCTION_KEY:
			{
				static const int32 kFunctionKeys[12] = {
					F1_KEY, F2_KEY, F3_KEY, F4_KEY, F5_KEY, F6_KEY,
					F7_KEY, F8_KEY, F9_KEY, F10_KEY, F11_KEY, F12_KEY
				};
				for (int32 i = 0; i < 12; i++) {
					if (key == kFunctionKeys[i])
						return (GhosttyKey)(GHOSTTY_KEY_F1 + i);
				}
			}
			break;
		case B_TAB:
			return GHOSTTY_KEY_TAB;
		case B_ESCAPE:
			return GHOSTTY_KEY_ESCAPE;
	}

	// Printable characters (including Ctrl+letter, where the produced byte
	// is a control character but rawChar is the letter).
	int32 c = rawChar;
	if (c >= 'a' && c <= 'z')
		return (GhosttyKey)(GHOSTTY_KEY_A + (c - 'a'));
	if (c >= 'A' && c <= 'Z')
		return (GhosttyKey)(GHOSTTY_KEY_A + (c - 'A'));
	if (c >= '0' && c <= '9')
		return (GhosttyKey)(GHOSTTY_KEY_DIGIT_0 + (c - '0'));
	if (c == ' ')
		return GHOSTTY_KEY_SPACE;

	return GHOSTTY_KEY_UNIDENTIFIED;
}


GhosttyMods
_HaikuModsToGhosttyMods(int32 mod)
{
	GhosttyMods mods = 0;
	if ((mod & B_SHIFT_KEY) != 0)
		mods |= GHOSTTY_MODS_SHIFT;
	if ((mod & B_CONTROL_KEY) != 0)
		mods |= GHOSTTY_MODS_CTRL;
	if ((mod & B_OPTION_KEY) != 0)
		mods |= GHOSTTY_MODS_ALT;
	if ((mod & B_COMMAND_KEY) != 0)
		mods |= GHOSTTY_MODS_SUPER;
	if ((mod & B_CAPS_LOCK) != 0)
		mods |= GHOSTTY_MODS_CAPS_LOCK;
	if ((mod & B_NUM_LOCK) != 0)
		mods |= GHOSTTY_MODS_NUM_LOCK;
	return mods;
}


GhosttyMouseButton
_HaikuButtonsToGhosttyButton(int32 buttons)
{
	// Haiku's button bits: primary = left, tertiary = middle,
	// secondary = right.
	if ((buttons & B_PRIMARY_MOUSE_BUTTON) != 0)
		return GHOSTTY_MOUSE_BUTTON_LEFT;
	if ((buttons & B_TERTIARY_MOUSE_BUTTON) != 0)
		return GHOSTTY_MOUSE_BUTTON_MIDDLE;
	if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0)
		return GHOSTTY_MOUSE_BUTTON_RIGHT;
	return GHOSTTY_MOUSE_BUTTON_UNKNOWN;
}


void
TermView::DefaultState::KeyDown(const char* bytes, int32 numBytes)
{
	int32 key;
	int32 mod;
	int32 rawChar;
	BMessage* currentMessage = fView->Looper()->CurrentMessage();
	if (currentMessage == NULL)
		return;

	currentMessage->FindInt32("modifiers", &mod);
	currentMessage->FindInt32("key", &key);
	currentMessage->FindInt32("raw_char", &rawChar);

	fView->_ActivateCursor(true);

	// Handle the Option key when used as Meta
	bool interpretMetaKey = fView->TextBuffer()->IsMode(MODE_INTERPRET_META_KEY);
	bool metaKeySendsEscape = fView->TextBuffer()->IsMode(MODE_META_KEY_SENDS_ESCAPE);
	if ((mod & B_LEFT_OPTION_KEY) != 0 && fView->fUseOptionAsMetaKey
		&& (interpretMetaKey || metaKeySendsEscape)) {
		const char* bytes;
		int8 numBytes;

		// Determine the character produced by the same keypress without the
		// Option key
		mod &= B_SHIFT_KEY | B_CAPS_LOCK | B_CONTROL_KEY;
		const int32 (*keymapTable)[128] = (mod == 0)
			? NULL
			: fView->fKeymapTableForModifiers.Get(mod);
		if (keymapTable == NULL) {
			bytes = (const char*)&rawChar;
			numBytes = 1;
		} else {
			bytes = &fView->fKeymapChars[(*keymapTable)[key]];
			numBytes = *(bytes++);
		}

		if (numBytes <= 0)
			return;

		fView->_ScrollTo(0, true);

		char outputBuffer[2];
		const char* toWrite = bytes;

		if (metaKeySendsEscape) {
			fView->fShell->Write("\e", 1);
		} else if (numBytes == 1) {
			char byte = *bytes | 0x80;

			// The eighth bit has special meaning in UTF-8, so if that encoding
			// is in use recode the output (as xterm does)
			if (fView->fEncoding == M_UTF8) {
				outputBuffer[0] = 0xc0 | ((byte >> 6) & 0x03);
				outputBuffer[1] = 0x80 | (byte & 0x3f);
				numBytes = 2;
			} else {
				outputBuffer[0] = byte;
				numBytes = 1;
			}
			toWrite = outputBuffer;
		}

		fView->fShell->Write(toWrite, numBytes);
		return;
	}

	// handle multi-byte chars
	if (numBytes > 1) {
		if (fView->fEncoding != M_UTF8) {
			char destBuffer[16];
			int32 destLen = sizeof(destBuffer);
			int32 state = 0;
			convert_from_utf8(fView->fEncoding, bytes, &numBytes, destBuffer,
				&destLen, &state, '?');
			fView->_ScrollTo(0, true);
			fView->fShell->Write(destBuffer, destLen);
			return;
		}

		fView->_ScrollTo(0, true);
		fView->fShell->Write(bytes, numBytes);
		return;
	}

	// Terminal-handled shortcuts (never sent to the PTY).
	if (*bytes == B_UP_ARROW && rawChar == B_UP_ARROW
		&& (mod & B_CONTROL_KEY) != 0 && (mod & B_SHIFT_KEY) != 0) {
		fView->_ScrollTo(fView->fScrollOffset - fView->fFontHeight, true);
		return;
	}
	if (*bytes == B_DOWN_ARROW && rawChar == B_DOWN_ARROW
		&& (mod & B_CONTROL_KEY) != 0 && (mod & B_SHIFT_KEY) != 0) {
		fView->_ScrollTo(fView->fScrollOffset + fView->fFontHeight, true);
		return;
	}
	if (*bytes == B_PAGE_UP && rawChar == B_PAGE_UP
		&& (mod & B_SHIFT_KEY) != 0) {
		fView->_ScrollTo(fView->fScrollOffset - fView->fFontHeight * fView->fRows,
			true);
		return;
	}
	if (*bytes == B_PAGE_DOWN && rawChar == B_PAGE_DOWN
		&& (mod & B_SHIFT_KEY) != 0) {
		fView->_ScrollTo(fView->fScrollOffset + fView->fFontHeight * fView->fRows,
			true);
		return;
	}

	GhosttyVT* ghostty = fView->fShell != NULL
		? fView->fShell->Ghostty() : NULL;
	bool kitty = ghostty != NULL && ghostty->KittyKeyboardEnabled();

	// Keep the old GhostTerminal legacy behavior for a few keys where the
	// libghostty encoder differs. Only applies when the program has not
	// enabled the Kitty keyboard protocol.
	if (!kitty) {
		// Modified Enter: old Terminal always sends CR (or CR LF with LNM).
		if (*bytes == B_RETURN && rawChar == B_RETURN) {
			const char* toWrite = fView->TextBuffer()->IsMode(MODE_LINEFEED_NEWLINE)
				? "\r\n" : "\r";
			fView->_ScrollTo(0, true);
			fView->fShell->Write(toWrite, strlen(toWrite));
			return;
		}

		// Ctrl+Shift+letter: old Terminal sends the control byte produced by
		// the keymap (the encoder would send a CSIu sequence).
		if ((mod & B_CONTROL_KEY) != 0 && (mod & B_SHIFT_KEY) != 0
			&& (unsigned char)*bytes < 0x20) {
			fView->_ScrollTo(0, true);
			fView->fShell->Write(bytes, 1);
			return;
		}
	}

	// Encode via libghostty-vt (legacy encoding, or Kitty when enabled).
	GhosttyKey ghosttyKey = _HaikuKeyToGhosttyKey(key, bytes, numBytes,
		rawChar);

	// The encoder expects the printable character the key produces, not a
	// control character. For Ctrl+letter, rawChar holds the letter.
	const char* utf8 = NULL;
	size_t utf8Len = 0;
	char charBuffer[4];
	if ((unsigned char)*bytes >= 0x20 && (unsigned char)*bytes != 0x7f) {
		utf8 = bytes;
		utf8Len = numBytes;
	} else if (rawChar >= 0x20 && rawChar < 0x7f) {
		int32 c = rawChar;
		if ((mod & B_SHIFT_KEY) != 0 && c >= 'a' && c <= 'z')
			c = c - 'a' + 'A';
		charBuffer[0] = (char)c;
		utf8 = charBuffer;
		utf8Len = 1;
	}

	uint32_t unshifted = 0;
	if (rawChar >= 0x20 && rawChar < 0x7f)
		unshifted = (uint32_t)rawChar;

	// A Shift that changed the produced character (e.g. Shift+; -> ':') was
	// consumed to produce it, so the encoder must not report Shift as a
	// binding modifier (otherwise it sends a CSIu sequence instead of the
	// plain character).
	GhosttyMods consumedMods = 0;
	if (utf8Len == 1 && rawChar >= 0x20 && rawChar < 0x7f
		&& (unsigned char)utf8[0] != (unsigned char)rawChar) {
		consumedMods |= GHOSTTY_MODS_SHIFT;
	}

	int32 repeat = 1;
	currentMessage->FindInt32("be:key_repeat", &repeat);
	GhosttyKeyAction action = repeat > 1
		? GHOSTTY_KEY_ACTION_REPEAT : GHOSTTY_KEY_ACTION_PRESS;

	uint8_t encoded[64];
	size_t encodedLen = 0;
	if (ghostty != NULL) {
		encodedLen = ghostty->EncodeKey(ghosttyKey,
			_HaikuModsToGhosttyMods(mod), consumedMods, action,
			utf8, utf8Len, unshifted, encoded, sizeof(encoded));
	}

	if (encodedLen > 0) {
		if (fView->fEncoding != M_UTF8) {
			char destBuffer[64];
			int32 destLen = sizeof(destBuffer);
			int32 state = 0;
			int32 sourceLen = (int32)encodedLen;
			convert_from_utf8(fView->fEncoding, (const char*)encoded,
				&sourceLen, destBuffer, &destLen, &state, '?');
			fView->_ScrollTo(0, true);
			fView->fShell->Write(destBuffer, destLen);
			return;
		}

		fView->_ScrollTo(0, true);
		fView->fShell->Write(encoded, encodedLen);
		return;
	}

	// Fallback (no Ghostty attached, or encoder produced nothing):
	// write the bytes the key produced.
	fView->_ScrollTo(0, true);
	fView->fShell->Write(bytes, numBytes);
}

void
TermView::DefaultState::MouseDown(BPoint where, int32 buttons, int32 modifiers)
{
	if (fView->TextBuffer()->IsMouseTracking()) {
		GhosttyVT* ghostty = fView->fShell != NULL
			? fView->fShell->Ghostty() : NULL;
		if (ghostty != NULL)
			ghostty->GestureReset();
		fView->_SendMouseEvent(where, buttons, modifiers, false, false);
		return;
	}

	// paste button
	if ((buttons & (B_SECONDARY_MOUSE_BUTTON | B_TERTIARY_MOUSE_BUTTON)) != 0) {
		fView->Paste(fView->fMouseClipboard);
		return;
	}

	// select region
	if (buttons == B_PRIMARY_MOUSE_BUTTON) {
		fView->fSelectState->Prepare(where, modifiers);
		fView->_NextState(fView->fSelectState);
	}
}


void
TermView::DefaultState::MouseMoved(BPoint where, uint32 transit,
	const BMessage* dragMessage, int32 modifiers)
{
	if (_CheckEnterHyperLinkState(modifiers))
		return;

	_StandardMouseMoved(where, modifiers);
}


void
TermView::DefaultState::MouseUp(BPoint where, int32 buttons)
{
	if (fView->TextBuffer()->IsMouseTracking()) {
		fView->_SendMouseEvent(where, buttons, 0, false, true);
	}
}


void
TermView::DefaultState::WindowActivated(bool active)
{
	if (active)
		_CheckEnterHyperLinkState(fView->fModifiers);
}


bool
TermView::DefaultState::_CheckEnterHyperLinkState(int32 modifiers)
{
	if ((modifiers & B_COMMAND_KEY) != 0 && fView->Window()->IsActive()) {
		fView->_NextState(fView->fHyperLinkState);
		return true;
	}

	return false;
}


// #pragma mark - SelectState


TermView::SelectState::SelectState(TermView* view)
	:
	StandardBaseState(view),
	fLastMousePos(0, 0)
{
}


void
TermView::SelectState::_StopAutoScroll()
{
	if (fView->fAutoScrollRunner != NULL) {
		delete fView->fAutoScrollRunner;
		fView->fAutoScrollRunner = NULL;
	}
}


void
TermView::SelectState::_ApplyGestureSelection(
	const GhosttySelection* selection, bool clearWhenNull)
{
	if (selection == NULL) {
		if (clearWhenNull)
			fView->_Deselect();
		return;
	}

	GhosttyVT* ghostty = fView->fShell != NULL
		? fView->fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return;

	BAutolock _(fView->fTextBuffer);
	ghostty->SetSelection(*selection);
	// The render state carries the per-row selection ranges used for
	// drawing, so refresh it right away and redraw the selection.
	ghostty->Update(fView->fTextBuffer);
	fView->fTextBuffer->DirtyInfo().Reset();
	fView->_SyncSelectionFromTerminal();
}


void
TermView::SelectState::Prepare(BPoint where, int32 modifiers)
{
	int32 clicks;
	fView->Window()->CurrentMessage()->FindInt32("clicks", &clicks);

	if (fView->_HasSelection()) {
		TermPos inPos = fView->_ConvertToScreen(where);
		if (fView->fSelection.RangeContains(inPos)) {
			if (modifiers & B_CONTROL_KEY) {
				BPoint p;
				uint32 bt;
				do {
					fView->GetMouse(&p, &bt);

					if (bt == 0) {
						fView->_Deselect();
						return;
					}

					snooze(40000);

				} while (abs((int)(where.x - p.x)) < 4
					&& abs((int)(where.y - p.y)) < 4);

				fView->InitiateDrag();
				return;
			}
		}
	}

	fView->SetMouseEventMask(B_POINTER_EVENTS | B_KEYBOARD_EVENTS,
		B_NO_POINTER_HISTORY | B_LOCK_WINDOW_FOCUS);

	fLastMousePos = where;

	TermPos clickPos = fView->_ConvertToScreen(where);
	TermPos viewportPos = fView->_ConvertToTerminal(where);

	// If clicks larger than 3, reset mouse click counter.
	clicks = (clicks - 1) % 3 + 1;

	GhosttyVT* ghostty = fView->fShell != NULL
		? fView->fShell->Ghostty() : NULL;
	GhosttySelection selection;
	bool hasSelection = false;
	if (ghostty != NULL) {
		hasSelection = ghostty->GesturePress(viewportPos.x, viewportPos.y,
			where.x, where.y, clicks, selection);
	}

	if (modifiers & B_SHIFT_KEY) {
		// Extend the existing selection to the clicked cell (or the word /
		// line under it for double / triple clicks).
		fView->fInitialSelectionStart = clickPos;
		fView->fInitialSelectionEnd = clickPos;

		if (!fView->_HasSelection())
			return;

		if (hasSelection && ghostty != NULL) {
			TermPos start, end;
			if (ghostty->SelectionToRange(selection, start, end)) {
				if (start < fView->fSelection.Start())
					fView->_ExtendSelection(start, false, false);
				else if (end > fView->fSelection.End())
					fView->_ExtendSelection(end, false, false);
			}
		} else
			fView->_ExtendSelection(clickPos, true, false);
		return;
	}

	fView->fInitialSelectionStart = clickPos;
	fView->fInitialSelectionEnd = clickPos;

	_ApplyGestureSelection(hasSelection ? &selection : NULL, true);
}


bool
TermView::SelectState::MessageReceived(BMessage* message)
{
	if (message->what == kAutoScroll) {
		_AutoScrollUpdate();
		return true;
	}

	return false;
}


void
TermView::SelectState::MouseMoved(BPoint where, uint32 transit,
	const BMessage* message, int32 modifiers)
{
	if (_StandardMouseMoved(where, modifiers))
		return;

	GhosttyVT* ghostty = fView->fShell != NULL
		? fView->fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return;

	fLastMousePos = where;

	TermPos viewportPos = fView->_ConvertToTerminal(where);
	GhosttySelection selection;
	GhosttySelectionGestureAutoscroll autoscroll;
	bool hasSelection = ghostty->GestureDrag(viewportPos.x, viewportPos.y,
		where.x, where.y, selection, autoscroll);

	if (hasSelection)
		_ApplyGestureSelection(&selection, false);

	if (autoscroll != GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE) {
		if (fView->fAutoScrollRunner == NULL) {
			BMessage message(kAutoScroll);
			fView->fAutoScrollRunner = new (std::nothrow) BMessageRunner(
				BMessenger(fView), &message, 10000);
		}
	} else
		_StopAutoScroll();
}


void
TermView::SelectState::MouseUp(BPoint where, int32 buttons)
{
	_StopAutoScroll();

	GhosttyVT* ghostty = fView->fShell != NULL
		? fView->fShell->Ghostty() : NULL;
	if (ghostty != NULL) {
		TermPos viewportPos = fView->_ConvertToTerminal(where);
		ghostty->GestureRelease(viewportPos.x, viewportPos.y);
	}

	// When releasing the first mouse button, we copy the selected text to the
	// clipboard.

	if (fView->TextBuffer()->IsMouseTracking()) {
		fView->_SendMouseEvent(where, 0, 0, false, true);
	} else if ((buttons & B_PRIMARY_MOUSE_BUTTON) == 0
		&& (fView->fMouseButtons & B_PRIMARY_MOUSE_BUTTON) != 0) {
		fView->Copy(fView->fMouseClipboard);
	}

	fView->_NextState(fView->fDefaultState);
}


void
TermView::SelectState::_AutoScrollUpdate()
{
	if (fView->fAutoScrollRunner == NULL)
		return;

	GhosttyVT* ghostty = fView->fShell != NULL
		? fView->fShell->Ghostty() : NULL;
	if (ghostty == NULL) {
		_StopAutoScroll();
		return;
	}

	TermPos viewportPos = fView->_ConvertToTerminal(fLastMousePos);
	GhosttySelection selection;
	GhosttySelectionGestureAutoscroll autoscroll;
	bool hasSelection = ghostty->GestureAutoscrollTick(viewportPos.x,
		viewportPos.y, fLastMousePos.x, fLastMousePos.y, selection,
		autoscroll);

	if (hasSelection)
		_ApplyGestureSelection(&selection, false);

	// The gesture scrolled the viewport one row; rebuild the buffer and
	// redraw everything.
	fView->_RefreshAfterViewportChange();

	if (autoscroll == GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE)
		_StopAutoScroll();
}


// #pragma mark - HyperLinkState


TermView::HyperLinkState::HyperLinkState(TermView* view)
	:
	State(view),
	fURLCharClassifier(kURLAdditionalWordCharacters),
	fPathComponentCharClassifier(
		BString(kDefaultAdditionalWordCharacters).RemoveFirst("/")),
	fCurrentDirectory(),
	fHighlight(),
	fHighlightActive(false)
{
	fHighlight.SetHighlighter(this);
}


void
TermView::HyperLinkState::Entered()
{
	ActiveProcessInfo activeProcessInfo;
	if (fView->GetActiveProcessInfo(activeProcessInfo))
		fCurrentDirectory = activeProcessInfo.CurrentDirectory();
	else
		fCurrentDirectory.Truncate(0);

	_UpdateHighlight();
}


void
TermView::HyperLinkState::Exited()
{
	_DeactivateHighlight();
}


void
TermView::HyperLinkState::ModifiersChanged(int32 oldModifiers, int32 modifiers)
{
	if ((modifiers & B_COMMAND_KEY) == 0)
		fView->_NextState(fView->fDefaultState);
	else
		_UpdateHighlight();
}


void
TermView::HyperLinkState::MouseDown(BPoint where, int32 buttons,
	int32 modifiers)
{
	TermPos start;
	TermPos end;
	HyperLink link;

	bool pathPrefixOnly = (modifiers & B_SHIFT_KEY) != 0;
	if (!_GetHyperLinkAt(where, pathPrefixOnly, link, start, end))
		return;

	if ((buttons & B_PRIMARY_MOUSE_BUTTON) != 0) {
		link.Open();
	} else if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0) {
		fView->fHyperLinkMenuState->Prepare(where, link);
		fView->_NextState(fView->fHyperLinkMenuState);
	}
}


void
TermView::HyperLinkState::MouseMoved(BPoint where, uint32 transit,
	const BMessage* message, int32 modifiers)
{
	_UpdateHighlight(where, modifiers);
}


void
TermView::HyperLinkState::WindowActivated(bool active)
{
	if (!active)
		fView->_NextState(fView->fDefaultState);
}


void
TermView::HyperLinkState::VisibleTextBufferChanged()
{
	_UpdateHighlight();
}


rgb_color
TermView::HyperLinkState::ForegroundColor()
{
	return make_color(0, 0, 255);
}


rgb_color
TermView::HyperLinkState::BackgroundColor()
{
	return fView->fTextBackColor;
}


uint32
TermView::HyperLinkState::AdjustTextAttributes(uint32 attributes)
{
	return attributes | UNDERLINE;
}


bool
TermView::HyperLinkState::_GetHyperLinkAt(BPoint where, bool pathPrefixOnly,
	HyperLink& _link, TermPos& _start, TermPos& _end)
{
	TerminalBuffer* textBuffer = fView->fTextBuffer;
	BAutolock textBufferLocker(textBuffer);

	TermPos pos = fView->_ConvertToTerminal(where);

	// OSC 8 hyperlinks: ask libghostty-vt for the hyperlink URI at this cell
	// and the contiguous run of cells sharing it.
	if (fView->fShell != NULL && fView->fShell->Ghostty() != NULL) {
		BString uri;
		int32 startX = pos.x;
		int32 endX = pos.x + 1;
		if (fView->fShell->Ghostty()->HyperlinkSpan(
				fView->_ScreenRow(pos.y), pos.x, uri, startX, endX)) {
			_start = TermPos(startX, pos.y);
			_end = TermPos(endX, pos.y);
			_link = HyperLink(uri, HyperLink::TYPE_OSC_URL);
			return true;
		}
	}

	// try to get a URL first
	BString text;
	if (!textBuffer->FindWord(pos, &fURLCharClassifier, false, _start, _end))
		return false;

	text.Truncate(0);
	textBuffer->GetStringFromRegion(text, _start, _end);
	text.Trim();

	// We're only happy, if it has a protocol part which we know.
	int32 colonIndex = text.FindFirst(':');
	if (colonIndex >= 0) {
		BString protocol(text, colonIndex);
		if (strstr(kKnownURLProtocols, protocol) != NULL) {
			_link = HyperLink(text, HyperLink::TYPE_URL);
			return true;
		}
	}

	// no obvious URL -- try file name
	if (!textBuffer->FindWord(pos, fView->fCharClassifier, false, _start, _end))
		return false;

	// In path-prefix-only mode we determine the end position anew by omitting
	// the '/' in the allowed word chars.
	if (pathPrefixOnly) {
		TermPos componentStart;
		TermPos componentEnd;
		if (textBuffer->FindWord(pos, &fPathComponentCharClassifier, false,
				componentStart, componentEnd)) {
			_end = componentEnd;
		} else {
			// That means pos points to a '/'. We simply use the previous
			// position.
			_end = pos;
			if (_start == _end) {
				// Well, must be just "/". Advance to the next position.
				if (!textBuffer->NextLinePos(_end, false))
					return false;
			}
		}
	}

	text.Truncate(0);
	textBuffer->GetStringFromRegion(text, _start, _end);
	text.Trim();
	if (text.IsEmpty())
		return false;

	// Collect a list of colons in the string and their respective positions in
	// the text buffer. We do this up-front so we can unlock the text buffer
	// while we're doing all the entry existence tests.
	typedef Array<CharPosition> ColonList;
	ColonList colonPositions;
	TermPos searchPos = _start;
	for (int32 index = 0; (index = text.FindFirst(':', index)) >= 0;) {
		TermPos foundStart;
		TermPos foundEnd;
		if (!textBuffer->Find(":", searchPos, true, true, false, foundStart,
				foundEnd)) {
			return false;
		}

		CharPosition colonPosition;
		colonPosition.index = index;
		colonPosition.position = foundStart;
		if (!colonPositions.Add(colonPosition))
			return false;

		index++;
		searchPos = foundEnd;
	}

	textBufferLocker.Unlock();

	// Since we also want to consider ':' a potential path delimiter, in two
	// nested loops we chop off components from the beginning respective the
	// end.
	BString originalText = text;
	TermPos originalStart = _start;
	TermPos originalEnd = _end;

	int32 colonCount = colonPositions.Count();
	for (int32 startColonIndex = -1; startColonIndex < colonCount;
			startColonIndex++) {
		int32 startIndex;
		if (startColonIndex < 0) {
			startIndex = 0;
			_start = originalStart;
		} else {
			startIndex = colonPositions[startColonIndex].index + 1;
			_start = colonPositions[startColonIndex].position;
			if (_start >= pos)
				break;
			_start.x++;
				// Note: This is potentially a non-normalized position (i.e.
				// the end of a soft-wrapped line). While not that nice, it
				// works anyway.
		}

		for (int32 endColonIndex = colonCount; endColonIndex > startColonIndex;
				endColonIndex--) {
			int32 endIndex;
			if (endColonIndex == colonCount) {
				endIndex = originalText.Length();
				_end = originalEnd;
			} else {
				endIndex = colonPositions[endColonIndex].index;
				_end = colonPositions[endColonIndex].position;
				if (_end <= pos)
					break;
			}

			originalText.CopyInto(text, startIndex, endIndex - startIndex);
			if (text.IsEmpty())
				continue;

			// check, whether the file exists
			BString actualPath;
			if (_EntryExists(text, actualPath)) {
				_link = HyperLink(text, actualPath, HyperLink::TYPE_PATH);
				return true;
			}

			// As such this isn't an existing path. We also want to recognize:
			// * "<path>:<line>"
			// * "<path>:<line>:<column>"

			BString path = text;

			for (int32 i = 0; i < 2; i++) {
				int32 colonIndex = path.FindLast(':');
				if (colonIndex <= 0 || colonIndex == path.Length() - 1)
					break;

				char* numberEnd;
				strtol(path.String() + colonIndex + 1, &numberEnd, 0);
				if (*numberEnd != '\0')
					break;

				path.Truncate(colonIndex);
				if (_EntryExists(path, actualPath)) {
					BString address = path == actualPath
						? text
						: BString(actualPath) << (text.String() + colonIndex);
					_link = HyperLink(text, address,
						i == 0
							? HyperLink::TYPE_PATH_WITH_LINE
							: HyperLink::TYPE_PATH_WITH_LINE_AND_COLUMN);
					return true;
				}
			}
		}
	}

	return false;
}


bool
TermView::HyperLinkState::_EntryExists(const BString& path,
	BString& _actualPath) const
{
	if (path.IsEmpty())
		return false;

	if (path[0] == '/' || fCurrentDirectory.IsEmpty()) {
		_actualPath = path;
	} else if (path == "~" || path.StartsWith("~/")) {
		// Replace '~' with the user's home directory. We don't handle "~user"
		// here yet.
		BPath homeDirectory;
		if (find_directory(B_USER_DIRECTORY, &homeDirectory) != B_OK)
			return false;
		_actualPath = homeDirectory.Path();
		_actualPath << path.String() + 1;
	} else {
		_actualPath.Truncate(0);
		_actualPath << fCurrentDirectory << '/' << path;
	}

	struct stat st;
	return lstat(_actualPath, &st) == 0;
}


void
TermView::HyperLinkState::_UpdateHighlight()
{
	BPoint where;
	uint32 buttons;
	fView->GetMouse(&where, &buttons, false);
	_UpdateHighlight(where, fView->fModifiers);
}


void
TermView::HyperLinkState::_UpdateHighlight(BPoint where, int32 modifiers)
{
	TermPos start;
	TermPos end;
	HyperLink link;

	bool pathPrefixOnly = (modifiers & B_SHIFT_KEY) != 0;
	if (_GetHyperLinkAt(where, pathPrefixOnly, link, start, end))
		_ActivateHighlight(start, end);
	else
		_DeactivateHighlight();
}


void
TermView::HyperLinkState::_ActivateHighlight(const TermPos& start,
	const TermPos& end)
{
	if (fHighlightActive) {
		if (fHighlight.Start() == start && fHighlight.End() == end)
			return;

		_DeactivateHighlight();
	}

	fHighlight.SetRange(start, end);
	fView->_AddHighlight(&fHighlight);
	BCursor cursor(B_CURSOR_ID_FOLLOW_LINK);
	fView->SetViewCursor(&cursor);
	fHighlightActive = true;
}


void
TermView::HyperLinkState::_DeactivateHighlight()
{
	if (fHighlightActive) {
		fView->_RemoveHighlight(&fHighlight);
		BCursor cursor(B_CURSOR_ID_SYSTEM_DEFAULT);
		fView->SetViewCursor(&cursor);
		fHighlightActive = false;
	}
}


// #pragma mark - HyperLinkMenuState


class TermView::HyperLinkMenuState::PopUpMenu : public BPopUpMenu {
public:
	PopUpMenu(const BMessenger& messageTarget)
		:
		BPopUpMenu("open hyperlink"),
		fMessageTarget(messageTarget)
	{
		SetAsyncAutoDestruct(true);
	}

	~PopUpMenu()
	{
		fMessageTarget.SendMessage(kMessageMenuClosed);
	}

private:
	BMessenger	fMessageTarget;
};


TermView::HyperLinkMenuState::HyperLinkMenuState(TermView* view)
	:
	State(view),
	fLink()
{
}


void
TermView::HyperLinkMenuState::Prepare(BPoint point, const HyperLink& link)
{
	fLink = link;

	// open context menu
	PopUpMenu* menu = new PopUpMenu(fView);
	BLayoutBuilder::Menu<> menuBuilder(menu);
	switch (link.GetType()) {
		case HyperLink::TYPE_URL:
		case HyperLink::TYPE_OSC_URL:
			menuBuilder
				.AddItem(B_TRANSLATE("Open link"), kMessageOpenLink)
				.AddItem(B_TRANSLATE("Copy link location"), kMessageCopyLink);
			break;

		case HyperLink::TYPE_PATH:
		case HyperLink::TYPE_PATH_WITH_LINE:
		case HyperLink::TYPE_PATH_WITH_LINE_AND_COLUMN:
			menuBuilder.AddItem(B_TRANSLATE("Open path"), kMessageOpenLink);
			menuBuilder.AddItem(B_TRANSLATE("Copy path"), kMessageCopyLink);
			if (fLink.Text() != fLink.Address()) {
				menuBuilder.AddItem(B_TRANSLATE("Copy absolute path"),
					kMessageCopyAbsolutePath);
			}
			break;
	}
	menu->SetTargetForItems(fView);
	menu->Go(fView->ConvertToScreen(point), true, true, true);
}


void
TermView::HyperLinkMenuState::Exited()
{
	fLink = HyperLink();
}


bool
TermView::HyperLinkMenuState::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMessageOpenLink:
			if (fLink.IsValid())
				fLink.Open();
			return true;

		case kMessageCopyLink:
		case kMessageCopyAbsolutePath:
		{
			if (fLink.IsValid()) {
				BString toCopy = fLink.Address();

				if (!be_clipboard->Lock())
					return true;

				be_clipboard->Clear();

				if (BMessage *data = be_clipboard->Data()) {
					data->AddData("text/plain", B_MIME_TYPE, toCopy.String(),
						toCopy.Length());
					be_clipboard->Commit();
				}

				be_clipboard->Unlock();
			}
			return true;
		}

		case kMessageMenuClosed:
			fView->_NextState(fView->fDefaultState);
			return true;
	}

	return false;
}
