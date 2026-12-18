/*
 * Copyright 2026, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * GhostTerminal - libghostty-vt wrapper.
 */
#ifndef GHOSTTY_VT_WRAPPER_H
#define GHOSTTY_VT_WRAPPER_H


#include <stddef.h>
#include <stdint.h>

#include <Locker.h>
#include <SupportDefs.h>

#include <ghostty/vt.h>

#include "TerminalLine.h"
#include "TermPos.h"


class BString;
class Shell;
class TerminalBuffer;
struct TerminalImagePlacement;


/*!
	Thin C++ wrapper around a libghostty-vt terminal instance.

	GhosttyVT owns the GhosttyTerminal handle and serialises access to it.
	libghostty-vt is single-writer: all ghostty_terminal_vt_write() calls
	must happen on one thread (the PTY reader), while render-state updates
	and queries happen on the window thread. Both paths take Lock().
*/
class GhosttyVT {
public:
								GhosttyVT();
								~GhosttyVT();

			status_t			Init(int columns, int rows,
									int32 scrollbackLines,
									Shell* shell, TerminalBuffer* buffer);
			void				Free();

			// Writing (PTY reader thread)
			void				Write(const uint8_t* data, size_t len);
			status_t			Resize(int columns, int rows,
									int cellWidthPx = 0,
									int cellHeightPx = 0);

			// Options (window thread)
			void				SetColors(const rgb_color* palette,
									int32 paletteCount, rgb_color foreground,
									rgb_color background, rgb_color cursor);
			void				SetCursorStyle(int32 style, bool blink);

			// Render bridge: update the render state from the terminal and
			// populate the given TerminalBuffer screen, cursor and modes.
			// Called on the window thread.
			void				Update(TerminalBuffer* buffer);

			// Accessors
			inline GhosttyTerminal
								Handle() const { return fTerminal; }
			int					Columns() const;
			int					Rows() const;
			bool				IsAlternateScreenActive() const;
			void				GetTitle(BString& title) const;
			bool				GetMode(GhosttyMode mode) const;
			bool				IsMouseTracking() const;
			bool				IsMouseMotionTracking() const;
			bool				KittyKeyboardEnabled() const;

			// Kitty graphics: collect the placements visible on screen into
			// `out` (at most `max`). Returns the number of placements.
			// Reads from the render state, so call right after Update().
			int32				ReadImagePlacements(
									TerminalImagePlacement* out,
									int32 max) const;

			// Fetch the decoded pixels of one image. On success `pixels`
			// points to the library-owned buffer (valid until the next
			// terminal write) and `width`, `height`, `format` describe it.
			// `format` is a GhosttyKittyGraphicsImageFormat value.
			bool				ReadImagePixels(uint32_t imageID,
									const uint8_t** pixels,
									int32& width, int32& height,
									int32& format,
									uint64* generation) const;
			int32				CursorStyle() const
									{ return fCursorStyle; }

			// OSC 8 hyperlinks: fetch the URI at a screen position (row is
			// an absolute screen row: 0 = oldest scrollback row), and find
			// the contiguous run of cells on that row sharing the URI.
			bool				HyperlinkSpan(int32 row, int32 column,
									BString& uri, int32& startX, int32& endX);

			// Key encoding (legacy xterm encoding, or the Kitty keyboard
			// protocol when the running program has enabled it). Encodes one
			// key press and returns the number of bytes written into `buffer`
			// (or the required size if the buffer is too small). 0 means the
			// key produces no output.
			size_t				EncodeKey(GhosttyKey key, GhosttyMods mods,
									GhosttyMods consumedMods,
									GhosttyKeyAction action,
									const char* utf8, size_t utf8Len,
									uint32_t unshiftedCodepoint,
									uint8_t* buffer, size_t bufferLen);

			// Mouse encoding using the terminal's current mouse tracking
			// mode and output format. `x`/`y` are surface (view) pixel
			// coordinates. `button` may be GHOSTTY_MOUSE_BUTTON_UNKNOWN for
			// motion with no button held. `anyButtonPressed` should reflect
			// the button state for the event (used for out-of-viewport
			// motion). Returns the number of bytes written into `buffer`
			// (or the required size if the buffer is too small). 0 means the
			// event produces no output (e.g. mouse reporting is disabled).
			size_t				EncodeMouse(GhosttyMouseAction action,
									GhosttyMouseButton button,
									GhosttyMods mods, float x, float y,
									bool anyButtonPressed,
									uint8_t* buffer, size_t bufferLen);

			// Paste encoding: replaces unsafe control bytes with spaces,
			// wraps the text in bracketed-paste sequences when `bracketed`
			// is true, and converts newlines when it is not. `data` is
			// modified in place; the encoded result is written into
			// `buffer` (which must be at least `len` + 12 bytes). Returns
			// the number of bytes written, or 0 if there was nothing to
			// paste.
			size_t				EncodePaste(char* data, size_t len,
									bool bracketed, uint8_t* buffer,
									size_t bufferLen);

			// Selection and scrollback use absolute screen coordinates:
			// x = column, y = row where 0 is the oldest scrollback row and
			// total_rows - 1 is the bottom screen row (independent of the
			// viewport position).

			// Scroll the terminal viewport.
			void				ScrollViewport(GhosttyTerminalScrollViewportTag tag,
									intptr_t value = 0);

			// Scrollbar state in rows: total rows, viewport offset from the
			// top, and visible length.
			bool				GetScrollbar(GhosttyTerminalScrollbar& bar);

			// Active selection installed on the terminal (tracked by
			// libghostty across scrolls and history drops).
			bool				SetSelection(const GhosttySelection& selection);
			void				ClearSelection();
			bool				GetSelection(GhosttySelection& selection);

			// Derive the word/line selection at a screen position using
			// libghostty's selection rules. On success returns the exclusive
			// [start, end) range in screen coordinates.
			bool				SelectAll(GhosttySelection& selection);

			// Current selection as an exclusive [start, end) screen range.
			// Returns false when there is no selection.
			bool				SelectionRange(TermPos& start, TermPos& end);
			bool				SelectionToRange(const GhosttySelection& selection,
									TermPos& start, TermPos& end) const;

			// Install an exclusive [start, end) screen range as the terminal's
			// selection. An empty range clears the selection.
			void				SetSelectionRange(const TermPos& start,
									const TermPos& end);

			// Runtime scrollback limit change.
			void				SetScrollbackMaxLines(int32 lines);

			// Search (active area + scrollback, ASCII case-insensitive).
			bool				SearchSetNeedle(const char* needle);
			bool				SearchRun();
			// Select the next (older) / previous (newer) match and scroll the
			// viewport to it. Returns false if there are no matches.
			bool				SearchSelectNext();
			bool				SearchSelectPrev();
			bool				SearchSelectedMatch(GhosttySelection& selection);

			// Format the text in the exclusive [start, end) screen range as
			// plain text (soft-wrapped lines joined, trailing whitespace
			// trimmed), matching what Ghostty copies to the clipboard.
			bool				SelectionText(const TermPos& start,
									const TermPos& end, BString& text) const;

			// Selection gestures (libghostty GhosttySelectionGesture).
			// `clicks` is the platform's click count (1..3); the gesture's
			// own timing is bypassed and the count is applied directly.
			// Returns true when `out` holds a selection.
			bool				GesturePress(int32 viewportX, int32 viewportY,
									double x, double y, int32 clicks,
									GhosttySelection& out);
			bool				GestureDrag(int32 viewportX, int32 viewportY,
									double x, double y, GhosttySelection& out,
									GhosttySelectionGestureAutoscroll& autoscroll);
			void				GestureRelease(int32 viewportX, int32 viewportY);
			bool				GestureAutoscrollTick(int32 viewportX,
									int32 viewportY, double x, double y,
									GhosttySelection& out,
									GhosttySelectionGestureAutoscroll& autoscroll);
			void				GestureReset();

			// Locking
			void				Lock();
			void				Unlock();

			// Callbacks (public so the C trampolines can reach them)
			void				_OnWritePty(const uint8_t* data, size_t len);
			void				_OnBell();
			void				_OnTitleChanged();

private:
			void				_InstallCallbacks();
			void				_ConvertStyle(const GhosttyStyle& style,
									Attributes& attributes) const;
			bool				_ReadHyperlinkUri(int32 screenY, int32 column,
									BString& uri);
			bool				_ScreenPosToGridRef(int32 x, int32 y,
									GhosttyGridRef& ref) const;
			bool				_ViewportPosToGridRef(int32 x, int32 y,
									GhosttyGridRef& ref) const;
			bool				_ClampViewportPos(int32 x, int32 y,
									int32& clampedX, int32& clampedY) const;
			bool				_GridRefToScreenPos(const GhosttyGridRef& ref,
									TermPos& pos) const;
			bool				_SelectionToRange(const GhosttySelection& sel,
									TermPos& start, TermPos& end) const;
			TermPos				_ReadCursorPos() const;

private:
			GhosttyTerminal		fTerminal;
			GhosttyRenderState	fRenderState;
			GhosttyRenderStateRowIterator fRowIterator;
			GhosttyRenderStateRowCells fRowCells;
			mutable GhosttyRenderStateImageIterator fImageIterator;
			GhosttyKeyEncoder	fKeyEncoder;
			GhosttyKeyEvent		fKeyEvent;
			GhosttyMouseEncoder	fMouseEncoder;
			GhosttyMouseEvent	fMouseEvent;
			GhosttySearch		fSearch;
			GhosttySelectionGesture fGesture;
			GhosttySelectionGestureEvent fGesturePress;
			GhosttySelectionGestureEvent fGestureDrag;
			GhosttySelectionGestureEvent fGestureRelease;
			GhosttySelectionGestureEvent fGestureAutoscrollTick;
			uint32				fCellWidthPx;
			uint32				fCellHeightPx;
			mutable BLocker		fLocker;
			Shell*				fShell;
			TerminalBuffer*		fBuffer;
			uint64				fLastPlacementsGeneration;
			int32				fCursorStyle;
};


#endif	// GHOSTTY_VT_WRAPPER_H
