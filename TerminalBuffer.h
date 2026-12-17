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
#ifndef TERMINAL_BUFFER_H
#define TERMINAL_BUFFER_H

#include <GraphicsDefs.h>
#include <Locker.h>
#include <Messenger.h>

#include "BasicTerminalBuffer.h"


class GhosttyVT;
class TerminalBuffer : public BasicTerminalBuffer, public BLocker {
public:
								TerminalBuffer();
	virtual						~TerminalBuffer();

			status_t			Init(int32 width, int32 height,
									int32 historySize);

			void				SetListener(BMessenger listener);
			void				UnsetListener();

			// The libghostty-vt terminal backing this buffer. When set,
			// mode/cursor/alternate-screen/reverse-video queries are
			// answered from Ghostty directly instead of local copies.
			void				SetGhosttyVT(GhosttyVT* ghostty);

			int					Encoding() const;
			void				SetEncoding(int encoding);

			void				SetTitle(const char* title);
			void				SetCursorStyle(int32 style);
			int32				CursorStyle() const;
			void				SetPaletteColor(uint8 index, rgb_color color);
			inline const rgb_color*
								Palette() const { return fColorsPalette; }

			bool				IsMouseMode(MouseMode mouseMode) const;
			bool				IsMouseProtocol(MouseProtocol mouseProtocol) const;

			void				NotifyQuit(int32 reason);
			void				NotifyBufferChanged();

	virtual	status_t			ResizeTo(int32 width, int32 height);
	virtual	status_t			ResizeTo(int32 width, int32 height,
									int32 historyCapacity);

			bool				IsMode(uint32 mode) const;
			void				SetMode(uint32 mode);
			void				ResetMode(uint32 mode);

			bool				IsAlternateScreenActive() const;
			bool				IsScreenReverseVideoMode();

protected:
	virtual	void				NotifyListener();

private:
			int					fEncoding;

			rgb_color*			fColorsPalette;

			// listener/dirty region management
			BMessenger			fListener;
			bool				fListenerValid;

			uint32				fMode;
			int					fCursorStyle;
			GhosttyVT*			fGhostty;
};


#endif	// TERMINAL_BUFFER_H
