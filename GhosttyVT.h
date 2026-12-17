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
			int32				CursorStyle() const
									{ return fCursorStyle; }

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

private:
			GhosttyTerminal		fTerminal;
			GhosttyRenderState	fRenderState;
			GhosttyRenderStateRowIterator fRowIterator;
			GhosttyRenderStateRowCells fRowCells;
			mutable BLocker		fLocker;
			Shell*				fShell;
			TerminalBuffer*		fBuffer;
			int32				fSyncedHistoryRows;
			int32				fCursorStyle;
};


#endif	// GHOSTTY_VT_WRAPPER_H
