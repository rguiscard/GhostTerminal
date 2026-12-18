/*
 * Copyright 2013-2024, Haiku, Inc. All rights reserved.
 * Copyright 2008, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Ingo Weinhold, ingo_weinhold@gmx.de
 *		Siarzhuk Zharski, zharik@gmx.li
 */
#ifndef BASIC_TERMINAL_BUFFER_H
#define BASIC_TERMINAL_BUFFER_H

#include <limits.h>
#include <stack>

#include "HistoryBuffer.h"
#include "TermPos.h"
#include "UTF8Char.h"


class BString;
class TerminalCharClassifier;
struct TerminalLine;


// One image placement on the visible screen, as reported by the render
// state's image iterator. Coordinates are in cells relative to the top-left
// of the viewport (may be negative for placements partly outside).
struct TerminalImagePlacement {
	int32		imageID;
	uint64		generation;
	int32		layer;
	int32		z;
	int32		viewportCol;
	int32		viewportRow;
	int32		gridCols;
	int32		gridRows;
	int32		cellOffsetX;
	int32		cellOffsetY;
	int32		pixelWidth;
	int32		pixelHeight;
	int32		sourceX;
	int32		sourceY;
	int32		sourceWidth;
	int32		sourceHeight;
};


struct TerminalBufferDirtyInfo {
	int32	linesScrolled;			// number of lines added to the history
	int32	dirtyTop;				// dirty line range
	int32	dirtyBottom;			//
	bool	invalidateAll;
	bool	messageSent;			// listener has been notified

	bool IsDirtyRegionValid() const
	{
		return dirtyTop <= dirtyBottom;
	}

	void ExtendDirtyRegion(int32 top, int32 bottom)
	{
		if (top < dirtyTop)
			dirtyTop = top;
		if (bottom > dirtyBottom)
			dirtyBottom = bottom;
	}

	void Reset()
	{
		linesScrolled = 0;
		dirtyTop = INT_MAX;
		dirtyBottom = INT_MIN;
		invalidateAll = false;
		messageSent = false;
	}

	TerminalBufferDirtyInfo()
	{
		Reset();
	}
};


class BasicTerminalBuffer {
public:
								BasicTerminalBuffer();
	virtual						~BasicTerminalBuffer();

			status_t			Init(int32 width, int32 height,
									int32 historyCapacity);

			int32				Width() const		{ return fWidth; }
			int32				Height() const		{ return fHeight; }
	inline	int32				HistorySize() const;
	inline	int32				HistoryCapacity() const;

			bool				IsAlternateScreenActive() const
									{ return fAlternateScreenActive; }

			TerminalBufferDirtyInfo& DirtyInfo()	{ return fDirtyInfo; }

			const TerminalImagePlacement* Images() const
									{ return fImages; }
			int32				ImageCount() const	{ return fImageCount; }

	virtual	status_t			ResizeTo(int32 width, int32 height);
	virtual	status_t			ResizeTo(int32 width, int32 height,
									int32 historyCapacity);
			status_t			SetHistoryCapacity(int32 historyCapacity);
			void				Clear(bool resetCursor);

			void				SynchronizeWith(
									const BasicTerminalBuffer* other,
									int32 offset, int32 dirtyTop,
									int32 dirtyBottom);

			bool				IsFullWidthChar(int32 row, int32 column) const;
			int					GetChar(int32 row, int32 column,
									UTF8Char& character,
									Attributes& attributes) const;
			void				GetCellAttributes(int32 row, int32 column,
									Attributes& attributes, uint32& count) const;
			int32				GetString(int32 row, int32 firstColumn,
									int32 lastColumn, char* buffer,
									Attributes& attributes) const;
			void				GetStringFromRegion(BString& string,
									const TermPos& start,
									const TermPos& end) const;
			bool				FindWord(const TermPos& pos,
									TerminalCharClassifier* classifier,
									bool findNonWords, TermPos& start,
									TermPos& end) const;
			int32				LineLength(int32 index) const;

			bool				PreviousLinePos(TermPos& pos) const;
			bool				NextLinePos(TermPos& pos, bool normalize) const;
									// normalize specifies that the returned
									// position must be a valid position, i.e.
									// actually point to a character (as opposed
									// to just pointing to the position after a
									// character).

			bool				Find(const char* pattern, const TermPos& start,
									bool forward, bool caseSensitive,
									bool matchWord, TermPos& matchStart,
									TermPos& matchEnd) const;

	inline	Attributes			GetAttributes();
	inline	void				SetAttributes(const Attributes& attributes);

			// snapshots and data capture for debugging
			void				MakeLinesSnapshots(time_t timeStamp,
									const char* fileName);
			void				StartStopDebugCapture();
			void				CaptureChar(char ch);

			// get and set cursor position
	inline	TermPos				Cursor() const			{ return fCursor; }

			// scroll region
	inline	void				ScrollBy(int32 numLines);

			// modes
			void				SetScreenReverseVideoMode(bool enabled);
			bool				IsScreenReverseVideoMode();

			// tab stops
			status_t			SetDefaultTabStops(int32 width);

			// Bridge API used by GhosttyVT to populate the screen from
			// libghostty's render state.
			void				BridgeSetAlternateScreen(bool alternate);
			void				BridgeSetLine(int32 row,
									const TerminalCell* cells, int32 length,
									bool softBreak);
			void				BridgeSetCursor(int32 x, int32 y);
			void				BridgeMarkDirty(int32 top, int32 bottom,
									bool invalidateAll);
			// Per-row selection range (inclusive columns) from the render
			// state, used for drawing the selection.
			void				BridgeSetRowSelection(int32 row,
									int32 startX, int32 endX);
			void				BridgeClearRowSelection(int32 row);
			bool				GetRowSelection(int32 row, int32& startX,
									int32& endX) const;
			void				BridgeClearScreen();
			void				BridgeSetImages(
									const TerminalImagePlacement* placements,
									int32 count);
			void				BridgeAddHistoryLine(const TerminalCell* cells,
									int32 length, bool softBreak);
			void				BridgeDropHistoryLines(int32 count);
			int32				BridgeHistorySize() const;
			int32				BridgeHistoryCapacity() const;

protected:
	virtual	void				NotifyListener();

	inline	int32				_LineIndex(int32 index) const;
	inline	TerminalLine*		_LineAt(int32 index) const;
	inline	TerminalLine*		_HistoryLineAt(int32 index,
									TerminalLine* lineBuffer) const;

	inline	void				_Invalidate(int32 top, int32 bottom);
			void				_InvalidateAll();

	static	TerminalLine**		_AllocateLines(int32 width, int32 count);
	static	void				_FreeLines(TerminalLine** lines, int32 count);
			void				_ClearLines(int32 first, int32 last);

			status_t			_ResizeHistory(int32 width,
									int32 historyCapacity);
			void				_ResizeRowSelection(int32 height);
			status_t			_ResizeSimple(int32 width, int32 height,
									int32 historyCapacity);
			status_t			_ResizeRewrap(int32 width, int32 height,
									int32 historyCapacity);
			void				_Scroll(int32 top, int32 bottom,
									int32 numLines);
	static	void				_TruncateLine(TerminalLine* line, int32 length);
			TerminalLine*		_GetPartialLineString(BString& string,
									int32 row, int32 startColumn,
									int32 endColumn) const;
			bool				_PreviousChar(TermPos& pos, UTF8Char& c) const;
			bool				_NextChar(TermPos& pos, UTF8Char& c) const;

			bool				_PreviousLinePos(TerminalLine* lineBuffer,
									TerminalLine*& line, TermPos& pos) const;
			bool				_NormalizeLinePos(TerminalLine* lineBuffer,
									TerminalLine*& line, TermPos& pos) const;

protected:
			// screen width/height
			int32				fWidth;
			int32				fHeight;

			// scroll region top/bottom
			int32				fScrollTop;		// first line to scroll
			int32				fScrollBottom;	// last line to scroll (incl.)

			// line buffers for the history (ring buffer)
			TerminalLine**		fScreen;
			int32				fScreenOffset;	// index of screen line 0
			HistoryBuffer*		fHistory;

			Attributes			fAttributes;

			// cursor position (origin: (0, 0))
			TermPos				fCursor;
			bool				fSoftWrappedCursor;

			bool				fAlternateScreenActive;
			bool				fScreenReverseVideoMode;
			bool*				fTabStops;

			int					fEncoding;
			int					fCaptureFile;

			// listener/dirty region management
			TerminalBufferDirtyInfo fDirtyInfo;

			// image placements on the visible screen (owned)
			TerminalImagePlacement* fImages;
			int32				fImageCount;

			// selection range per screen row (inclusive columns), -1 = none
			int32*				fRowSelStart;
			int32*				fRowSelEnd;
};


int32
BasicTerminalBuffer::HistorySize() const
{
	return fHistory != NULL ? fHistory->Size() : 0;
}


int32
BasicTerminalBuffer::HistoryCapacity() const
{
	return fHistory != NULL ? fHistory->Capacity() : 0;
}


Attributes
BasicTerminalBuffer::GetAttributes()
{
	return fAttributes;
}


void
BasicTerminalBuffer::SetAttributes(const Attributes& attributes)
{
	fAttributes = attributes;
}


void
BasicTerminalBuffer::ScrollBy(int32 numLines)
{
	_Scroll(fScrollTop, fScrollBottom, numLines);
}

#endif	// BASIC_TERMINAL_BUFFER_H
