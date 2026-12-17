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


class BString;
class Shell;
class TerminalBuffer;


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

			bool				IsInitialized() const
									{ return fTerminal != NULL; }

			// Writing (PTY reader thread)
			void				Write(const uint8_t* data, size_t len);
			status_t			Resize(int columns, int rows);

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
			int					ScrollbackRows() const;
			bool				IsAlternateScreenActive() const;
			void				GetTitle(BString& title) const;
			bool				GetMode(GhosttyMode mode) const;
			bool				KittyKeyboardEnabled() const;
			int32				CursorStyle() const
									{ return fCursorStyle; }

			// OSC 8 hyperlinks: fetch the URI at a buffer position (row is a
			// buffer line index: 0..rows-1 = screen, negative = history), and
			// find the contiguous run of cells on that row sharing the URI.
			bool				HyperlinkAt(int32 row, int32 column,
									BString& uri);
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
			void				_SyncHistory(TerminalBuffer* buffer);
			bool				_ReadHistoryRow(int32 historyY,
									TerminalCell* cells, int32& length);
			bool				_ReadHyperlinkUri(int32 screenY, int32 column,
									BString& uri);

private:
			GhosttyTerminal		fTerminal;
			GhosttyRenderState	fRenderState;
			GhosttyRenderStateRowIterator fRowIterator;
			GhosttyRenderStateRowCells fRowCells;
			GhosttyKeyEncoder	fKeyEncoder;
			GhosttyKeyEvent		fKeyEvent;
			mutable BLocker		fLocker;
			Shell*				fShell;
			TerminalBuffer*		fBuffer;
			int32				fSyncedHistoryRows;
			int32				fCursorStyle;
};


#endif	// GHOSTTY_VT_WRAPPER_H
