/*
 * Copyright 2001-2025, Haiku, Inc. All rights reserved.
 * Copyright 2003-2004 Kian Duffy, myob@users.sourceforge.net
 * Parts Copyright 1998-1999 Kazuho Okui and Takashi Murai.
 * All rights reserved. Distributed under the terms of the MIT license.
 *
 * Authors:
 *		Stefano Ceccherini, stefano.ceccherini@gmail.com
 *		Kian Duffy, myob@users.sourceforge.net
 *		Y.Hayakawa, hida@sawada.riec.tohoku.ac.jp
 *		Jonathan Schleifer, js@webkeks.org
 *		Simon South, simon@simonsouth.net
 *		Ingo Weinhold, ingo_weinhold@gmx.de
 *		Clemens Zeidler, haiku@Clemens-Zeidler.de
 *		Siarzhuk Zharski, zharik@gmx.li
 */


#include "TermView.h"

#include <stdlib.h>
#include <string.h>
#include <termios.h>

#include <algorithm>
#include <new>
#include <Alert.h>
#include <Application.h>
#include <Bitmap.h>
#include <Beep.h>
#include <Catalog.h>
#include <Clipboard.h>
#include <Debug.h>
#include <Directory.h>
#include <Dragger.h>
#include <Input.h>
#include <Locale.h>
#include <MenuItem.h>
#include <Message.h>
#include <MessageRunner.h>
#include <Node.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <PropertyInfo.h>
#include <Region.h>
#include <Roster.h>
#include <ScrollBar.h>
#include <ScrollView.h>
#include <String.h>
#include <StringView.h>
#include <UTF8.h>
#include <Window.h>

#include "ActiveProcessInfo.h"
#include "Colors.h"
#include "InlineInput.h"
#include "PrefHandler.h"
#include "GhosttyVT.h"
#include "Shell.h"
#include "ShellParameters.h"
#include "TermApp.h"
#include "TermConst.h"
#include "TerminalBuffer.h"
#include "TerminalCharClassifier.h"
#include "TermViewStates.h"
#include "VTkeymap.h"


#define ROWS_DEFAULT 25
#define COLUMNS_DEFAULT 80


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Terminal TermView"

static property_info sPropList[] = {
	{ "encoding",
	{B_GET_PROPERTY, 0},
	{B_DIRECT_SPECIFIER, 0},
	"get terminal encoding"},
	{ "encoding",
	{B_SET_PROPERTY, 0},
	{B_DIRECT_SPECIFIER, 0},
	"set terminal encoding"},
	{ "tty",
	{B_GET_PROPERTY, 0},
	{B_DIRECT_SPECIFIER, 0},
	"get tty name."},
	{ "command",
	{B_EXECUTE_PROPERTY, 0},
	{B_DIRECT_SPECIFIER, 0},
	"execute command"},
	{ 0  },
};


static const uint32 kUpdateSigWinch = 'Rwin';
static const uint32 kBlinkCursor = 'BlCr';

static const bigtime_t kSyncUpdateGranularity = 100000;	// 0.1 s

static const int32 kCursorBlinkIntervals = 3;
static const int32 kCursorVisibleIntervals = 2;
static const bigtime_t kCursorBlinkInterval = 500000;

static const rgb_color kBlackColor = { 0, 0, 0, 255 };
static const rgb_color kWhiteColor = { 255, 255, 255, 255 };

// secondary mouse button drop
const int32 kSecondaryMouseDropAction = 'SMDA';

enum {
	kInsert,
	kChangeDirectory,
	kLinkFiles,
	kMoveFiles,
	kCopyFiles
};


template<typename Type>
static inline Type
restrict_value(const Type& value, const Type& min, const Type& max)
{
	return value < min ? min : (value > max ? max : value);
}


template<typename Type>
static inline Type
saturated_add(Type a, Type b)
{
	const Type max = (Type)(-1);
	return (max - a >= b ? a + b : max);
}


//	#pragma mark - TextBufferSyncLocker


class TermView::TextBufferSyncLocker {
public:
	TextBufferSyncLocker(TermView* view)
		:
		fView(view)
	{
		fView->fTextBuffer->Lock();
	}

	~TextBufferSyncLocker()
	{
		fView->fTextBuffer->Unlock();

		if (fView->fVisibleTextBufferChanged)
			fView->_VisibleTextBufferChanged();
	}

private:
	TermView*	fView;
};


//	#pragma mark - TermView


TermView::TermView(BRect frame, const ShellParameters& shellParameters,
	int32 historySize)
	:
	BView(frame, "termview", B_FOLLOW_ALL,
		B_WILL_DRAW | B_FRAME_EVENTS | B_FULL_UPDATE_ON_RESIZE),
	fListener(NULL),
	fColumns(COLUMNS_DEFAULT),
	fRows(ROWS_DEFAULT),
	fEncoding(M_UTF8),
	fActive(false),
	fScrBufSize(historySize)
{
	status_t status = _InitObject(shellParameters);
	if (status != B_OK)
		throw status;
	SetTermSize(frame);
}


TermView::TermView(int rows, int columns,
	const ShellParameters& shellParameters, int32 historySize)
	:
	BView(BRect(0, 0, 0, 0), "termview", B_FOLLOW_ALL,
		B_WILL_DRAW | B_FRAME_EVENTS | B_FULL_UPDATE_ON_RESIZE),
	fListener(NULL),
	fColumns(columns),
	fRows(rows),
	fEncoding(M_UTF8),
	fActive(false),
	fScrBufSize(historySize)
{
	status_t status = _InitObject(shellParameters);
	if (status != B_OK)
		throw status;

	ResizeToPreferred();

	// TODO: Don't show the dragger, since replicant capabilities
	// don't work very well ATM.
	/*
	BRect rect(0, 0, 16, 16);
	rect.OffsetTo(Bounds().right - rect.Width(),
		Bounds().bottom - rect.Height());

	SetFlags(Flags() | B_DRAW_ON_CHILDREN | B_FOLLOW_ALL);
	AddChild(new BDragger(rect, this,
		B_FOLLOW_RIGHT|B_FOLLOW_BOTTOM, B_WILL_DRAW));*/
}


TermView::TermView(BMessage* archive)
	:
	BView(archive),
	fListener(NULL),
	fColumns(COLUMNS_DEFAULT),
	fRows(ROWS_DEFAULT),
	fEncoding(M_UTF8),
	fActive(false),
	fScrBufSize(1000)
{
	BRect frame = Bounds();

	if (archive->FindInt32("encoding", (int32*)&fEncoding) < B_OK)
		fEncoding = M_UTF8;
	if (archive->FindInt32("columns", (int32*)&fColumns) < B_OK)
		fColumns = COLUMNS_DEFAULT;
	if (archive->FindInt32("rows", (int32*)&fRows) < B_OK)
		fRows = ROWS_DEFAULT;

	int32 argc = 0;
	const char** argv = NULL;
	_GetArgumentsFromMessage(archive, argv, argc);

	// TODO: Retrieve colors, history size, etc. from archive
	status_t status = _InitObject(ShellParameters(argc, argv));
	delete[] argv;

	if (status != B_OK)
		throw status;

	bool useRect = false;
	if ((archive->FindBool("use_rect", &useRect) == B_OK) && useRect)
		SetTermSize(frame);
}


/*!	Initializes the object for further use.
	The members fRows, fColumns, fEncoding, and fScrBufSize must
	already be initialized; they are not touched by this method.
*/
status_t
TermView::_InitObject(const ShellParameters& shellParameters)
{
	SetFlags(Flags() | B_WILL_DRAW | B_FRAME_EVENTS
		| B_FULL_UPDATE_ON_RESIZE/* | B_INPUT_METHOD_AWARE*/);

	fShell = NULL;
	fWinchRunner = NULL;
	fCursorBlinkRunner = NULL;
	fAutoScrollRunner = NULL;
	fResizeRunner = NULL;
	fResizeView = NULL;
	fCharClassifier = NULL;
	fFontWidth = 0;
	fFontHeight = 0;
	fFontAscent = 0;
	fBoldStyle = BOLD_USE_FONT;
	fBrightenAnsi = true;
	fFrameResized = false;
	fResizeViewDisableCount = 0;
	fLastActivityTime = 0;
	fCursorState = 0;
	fCursor = TermPos(0, 0);
	fTextBuffer = NULL;
	fVisibleTextBufferChanged = false;
	fScrollBar = NULL;
	fInline = NULL;
	fTextForeColor = kBlackColor;
	fTextBackColor = kWhiteColor;
	fSelectForeColor = kWhiteColor;
	fSelectBackColor = kBlackColor;
	fCursorForeColor = fTextBackColor;
	fCursorBackColor = fTextForeColor;
	fScrollOffset = 0;
	fScrollTotal = 0;
	fScrollTop = 0;
	fScrollLen = 0;
	fLastSyncTime = 0;
	fScrolledSinceLastSync = 0;
	fSyncRunner = NULL;
	fConsiderClockedSync = false;
	fSelection.SetHighlighter(this);
	fSelection.SetRange(TermPos(0, 0), TermPos(0, 0));
	fKeymap = NULL;
	fKeymapChars = NULL;
	fUseOptionAsMetaKey = false;
	fMouseClipboard = be_clipboard;
	fDefaultState = new(std::nothrow) DefaultState(this);
	fSelectState = new(std::nothrow) SelectState(this);
	fHyperLinkState = new(std::nothrow) HyperLinkState(this);
	fHyperLinkMenuState = new(std::nothrow) HyperLinkMenuState(this);
	fActiveState = NULL;
	fImageCache = NULL;
	fImageCacheCount = 0;

	fTextBuffer = new(std::nothrow) TerminalBuffer;
	if (fTextBuffer == NULL)
		return B_NO_MEMORY;

	bool alternateScroll = PrefHandler::Default()->getBool(PREF_ALTERNATE_SCROLL);
	if (alternateScroll)
		fTextBuffer->SetMode(MODE_ALTERNATE_SCROLL);

	// TODO: Make the special word chars user-settable!
	fCharClassifier = new(std::nothrow) DefaultCharClassifier(
		kDefaultAdditionalWordCharacters);
	if (fCharClassifier == NULL)
		return B_NO_MEMORY;

	status_t error = fTextBuffer->Init(fColumns, fRows, fScrBufSize);
	if (error != B_OK)
		return error;
	fTextBuffer->SetEncoding(fEncoding);

	fShell = new (std::nothrow) Shell();
	if (fShell == NULL)
		return B_NO_MEMORY;

	SetTermFont(be_fixed_font);

	// set the shell parameters' encoding
	ShellParameters modifiedShellParameters(shellParameters);
	modifiedShellParameters.SetEncoding(fEncoding);

	error = _AttachShell(fShell, modifiedShellParameters);
	if (error < B_OK)
		return error;

	fHighlights.AddItem(&fSelection);

	if (fDefaultState == NULL || fSelectState == NULL || fHyperLinkState == NULL
		|| fHyperLinkMenuState == NULL) {
		return B_NO_MEMORY;
	}

	SetLowColor(fTextBackColor);
	SetViewColor(B_TRANSPARENT_32_BIT);

	_NextState(fDefaultState);

	return B_OK;
}


TermView::~TermView()
{
	Shell* shell = _DetachShell();
		// _DetachShell sets fShell to NULL

	delete fDefaultState;
	delete fSelectState;
	delete fHyperLinkState;
	delete fHyperLinkMenuState;
	delete fSyncRunner;
	delete fAutoScrollRunner;
	delete fCharClassifier;
	_ClearImageCache();
	delete fTextBuffer;
	delete shell;
}


bool
TermView::IsShellBusy() const
{
	return fShell != NULL && fShell->HasActiveProcesses();
}


bool
TermView::GetActiveProcessInfo(ActiveProcessInfo& _info) const
{
	if (fShell == NULL) {
		_info.Unset();
		return false;
	}

	return fShell->GetActiveProcessInfo(_info);
}


bool
TermView::GetShellInfo(ShellInfo& _info) const
{
	if (fShell == NULL) {
		_info = ShellInfo();
		return false;
	}

	_info = fShell->Info();
	return true;
}


/* static */
BArchivable *
TermView::Instantiate(BMessage* data)
{
	if (validate_instantiation(data, "TermView")) {
		TermView *view = new (std::nothrow) TermView(data);
		return view;
	}

	return NULL;
}


status_t
TermView::Archive(BMessage* data, bool deep) const
{
	status_t status = BView::Archive(data, deep);
	if (status == B_OK)
		status = data->AddString("add_on", TERM_SIGNATURE);
	if (status == B_OK)
		status = data->AddInt32("encoding", (int32)fEncoding);
	if (status == B_OK)
		status = data->AddInt32("columns", (int32)fColumns);
	if (status == B_OK)
		status = data->AddInt32("rows", (int32)fRows);

	if (data->ReplaceString("class", "TermView") != B_OK)
		data->AddString("class", "TermView");

	return status;
}


rgb_color
TermView::ForegroundColor()
{
	return fSelectForeColor;
}


rgb_color
TermView::BackgroundColor()
{
	return fSelectBackColor;
}


int32
TermView::_LineAt(float y) const
{
	int32 location = int32(y);

	// Make sure negative offsets are rounded towards the lower neighbor, too.
	if (location < 0)
		location -= fFontHeight - 1;

	return location / fFontHeight;
}


inline float
TermView::_LineOffset(int32 index) const
{
	return index * fFontHeight;
}


//! Convert a viewport row (0 = top of the visible viewport) to an absolute
//! screen row (0 = oldest scrollback row).
int32
TermView::_ScreenRow(int32 viewportRow) const
{
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	GhosttyTerminalScrollbar bar;
	if (ghostty == NULL || !ghostty->GetScrollbar(bar))
		return viewportRow;
	return viewportRow + (int32)bar.offset;
}


//! Convert a viewport (buffer) position to an absolute screen position.
TermPos
TermView::_ScreenPos(const TermPos& viewportPos) const
{
	return TermPos(viewportPos.x, viewportPos.y + _ScreenRow(0));
}


//! Convert an absolute screen position to a viewport (buffer) position.
TermPos
TermView::_ViewportPos(const TermPos& screenPos) const
{
	return TermPos(screenPos.x, screenPos.y - _ScreenRow(0));
}


//! Convert a view point to an absolute screen position.
TermPos
TermView::_ConvertToScreen(const BPoint& point) const
{
	return _ScreenPos(_ConvertToTerminal(point));
}


//! Invalidate a range given in absolute screen coordinates.
void
TermView::_InvalidateScreenRange(const TermPos& start, const TermPos& end)
{
	if (end < start)
		return;

	int32 offset = _ScreenRow(0);
	TermPos viewportStart(start.x, start.y - offset);
	TermPos viewportEnd(end.x, end.y - offset);

	// Clip to the visible viewport rows.
	if (viewportEnd.y < 0 || viewportStart.y >= fRows)
		return;
	if (viewportStart.y < 0) {
		viewportStart.y = 0;
		viewportStart.x = 0;
	}
	if (viewportEnd.y > fRows) {
		viewportEnd.y = fRows;
		viewportEnd.x = 0;
	}

	_InvalidateTextRange(viewportStart, viewportEnd);
}


//! Sync the stored selection range with the terminal's selection (libghostty
//! tracks it across scrolls, history drops, and reflow).
void
TermView::_SyncSelectionFromTerminal()
{
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return;

	TermPos start, end;
	bool hasSelection = ghostty->SelectionRange(start, end);

	TermPos oldStart = fSelection.Start();
	TermPos oldEnd = fSelection.End();
	bool hadSelection = !fSelection.IsEmpty();

	if (hasSelection) {
		fSelection.SetRange(start, end);
	} else {
		fSelection.SetRange(TermPos(0, 0), TermPos(0, 0));
	}

	if (hadSelection != hasSelection || oldStart != start || oldEnd != end) {
		if (hadSelection)
			_InvalidateScreenRange(oldStart, oldEnd);
		if (hasSelection)
			_InvalidateScreenRange(start, end);
	}

	if (!hasSelection && hadSelection) {
		fInitialSelectionStart.SetTo(0, 0);
		fInitialSelectionEnd.SetTo(0, 0);
	}
}


// convert view coordinates to terminal text buffer position
TermPos
TermView::_ConvertToTerminal(const BPoint &p) const
{
	return TermPos(p.x >= 0 ? (int32)p.x / fFontWidth : -1, _LineAt(p.y));
}


// convert terminal text buffer position to view coordinates
inline BPoint
TermView::_ConvertFromTerminal(const TermPos &pos) const
{
	return BPoint(fFontWidth * pos.x, _LineOffset(pos.y));
}


inline void
TermView::_InvalidateTextRect(int32 x1, int32 y1, int32 x2, int32 y2)
{
	// assume the worst case with full-width characters - invalidate 2 cells
	BRect rect(x1 * fFontWidth, _LineOffset(y1),
		(x2 + 1) * fFontWidth * 2 - 1, _LineOffset(y2 + 1) - 1);
//debug_printf("Invalidate((%f, %f) - (%f, %f))\n", rect.left, rect.top,
//rect.right, rect.bottom);
	Invalidate(rect);
}


void
TermView::GetPreferredSize(float *width, float *height)
{
	if (width)
		*width = fColumns * fFontWidth - 1;
	if (height)
		*height = fRows * fFontHeight - 1;
}


const char *
TermView::TerminalName() const
{
	if (fShell == NULL)
		return NULL;

	return fShell->TTYName();
}


//! Get width and height for terminal font
void
TermView::GetFontSize(float* _width, float* _height) const
{
	*_width = fFontWidth;
	*_height = fFontHeight;
}


int
TermView::Rows() const
{
	return fRows;
}


int
TermView::Columns() const
{
	return fColumns;
}


//! Set number of rows and columns in terminal
BRect
TermView::SetTermSize(int rows, int columns, bool notifyShell)
{
	// if nothing changed, don't do anything
	if (rows == fRows && columns == fColumns)
		return BRect(0, 0, fColumns * fFontWidth, fRows * fFontHeight);

//debug_printf("TermView::SetTermSize(%d, %d)\n", rows, columns);
	if (rows > 0)
		fRows = rows;
	if (columns > 0)
		fColumns = columns;

	// Keep the selection: libghostty tracks it through the resize/reflow.

	// Resize libghostty-vt first, so the bridge repopulates at the new size.
	if (fShell != NULL && fShell->Ghostty() != NULL)
		fShell->Ghostty()->Resize(columns, rows, (int)fFontWidth, fFontHeight);

	{
		BAutolock _(fTextBuffer);
		if (fTextBuffer->ResizeTo(columns, rows) != B_OK)
			return Bounds();
	}

//debug_printf("Invalidate()\n");
	Invalidate();

	if (fScrollBar != NULL) {
		_UpdateScrollBarRange();
		fScrollBar->SetSteps(fFontHeight, fFontHeight * fRows);
	}

	BRect rect(0, 0, fColumns * fFontWidth, fRows * fFontHeight);

	{
		TextBufferSyncLocker _(this);

		if (fShell != NULL && fShell->Ghostty() != NULL)
			fShell->Ghostty()->Update(fTextBuffer);

		_SynchronizeWithTextBuffer(0, -1);
	}

	if (notifyShell)
		fFrameResized = true;

	return rect;
}


void
TermView::SetTermSize(BRect rect, bool notifyShell)
{
	int rows;
	int columns;

	GetTermSizeFromRect(rect, &rows, &columns);
	SetTermSize(rows, columns, notifyShell);
}


void
TermView::GetTermSizeFromRect(const BRect &rect, int *_rows,
	int *_columns) const
{
	int columns = int((rect.IntegerWidth() + 1) / fFontWidth);
	int rows = int((rect.IntegerHeight() + 1) / fFontHeight);

	if (_rows)
		*_rows = rows;
	if (_columns)
		*_columns = columns;
}


void
TermView::SetTextColor(rgb_color fore, rgb_color back)
{
	fTextBackColor = back;
	fTextForeColor = fore;

	SetLowColor(fTextBackColor);
}


void
TermView::SetCursorColor(rgb_color fore, rgb_color back)
{
	fCursorForeColor = fore;
	fCursorBackColor = back;
}


void
TermView::SetSelectColor(rgb_color fore, rgb_color back)
{
	fSelectForeColor = fore;
	fSelectBackColor = back;
}


void
TermView::SetTermColor(uint index, rgb_color color, bool dynamic)
{
	if (!dynamic) {
		if (index < kTermColorCount)
			fTextBuffer->SetPaletteColor(index, color);
		_PushColorsToGhostty();
		return;
	}

	switch (index) {
		case 10:
			fTextForeColor = color;
			break;
		case 11:
			fTextBackColor = color;
			SetLowColor(fTextBackColor);
			break;
		case 12:
			fCursorBackColor = color;
			break;
		case 110:
			fTextForeColor = PrefHandler::Default()->getRGB(
								PREF_TEXT_FORE_COLOR);
			break;
		case 111:
			fTextBackColor = PrefHandler::Default()->getRGB(
								PREF_TEXT_BACK_COLOR);
			SetLowColor(fTextBackColor);
			break;
		case 112:
			fCursorBackColor = PrefHandler::Default()->getRGB(
								PREF_CURSOR_BACK_COLOR);
			break;
		default:
			break;
	}

	_PushColorsToGhostty();
}


void
TermView::_PushColorsToGhostty()
{
	if (fShell == NULL || fShell->Ghostty() == NULL)
		return;

	fShell->Ghostty()->SetColors(fTextBuffer->Palette(), kTermColorCount,
		fTextForeColor, fTextBackColor, fCursorBackColor);
}


status_t
TermView::GetTermColor(uint index, rgb_color* color) const
{
	if (color == NULL)
		return B_BAD_VALUE;

	switch (index) {
		case 10:
			*color = fTextForeColor;
			break;
		case 11:
			*color = fTextBackColor;
			break;
		case 12:
			*color = fCursorBackColor;
			break;
		default:
			return B_BAD_VALUE;
			break;
	}
	return B_OK;
}


int
TermView::Encoding() const
{
	return fEncoding;
}


void
TermView::SetEncoding(int encoding)
{
	fEncoding = encoding;

	if (fShell != NULL)
		fShell->SetEncoding(fEncoding);

	BAutolock _(fTextBuffer);
	fTextBuffer->SetEncoding(fEncoding);
}


void
TermView::SetKeymap(const key_map* keymap, const char* chars)
{
	fKeymap = keymap;
	fKeymapChars = chars;

	fKeymapTableForModifiers.Put(B_SHIFT_KEY,
		&fKeymap->shift_map);
	fKeymapTableForModifiers.Put(B_CAPS_LOCK,
		&fKeymap->caps_map);
	fKeymapTableForModifiers.Put(B_CAPS_LOCK | B_SHIFT_KEY,
		&fKeymap->caps_shift_map);
	fKeymapTableForModifiers.Put(B_CONTROL_KEY,
		&fKeymap->control_map);
}


void
TermView::SetUseOptionAsMetaKey(bool enable)
{
	fUseOptionAsMetaKey = enable && fKeymap != NULL && fKeymapChars != NULL;
}


void
TermView::SetMouseClipboard(BClipboard *clipboard)
{
	fMouseClipboard = clipboard;
}


void
TermView::GetTermFont(BFont *font) const
{
	if (font != NULL)
		*font = fHalfFont;
}


//! Sets font for terminal
void
TermView::SetTermFont(const BFont *font)
{
	float halfWidth = 0;

	fHalfFont = font;
	fBoldFont = font;
	uint16 face = fBoldFont.Face();
	fBoldFont.SetFace(B_BOLD_FACE | (face & ~B_REGULAR_FACE));

	fHalfFont.SetSpacing(B_FIXED_SPACING);

	// calculate half font's max width
	// Not Bounding, check only A-Z (For case of fHalfFont is KanjiFont.)
	for (int c = 0x20; c <= 0x7e; c++) {
		char buf[4];
		sprintf(buf, "%c", c);
		float tmpWidth = fHalfFont.StringWidth(buf);
		if (tmpWidth > halfWidth)
			halfWidth = tmpWidth;
	}

	fFontWidth = halfWidth;

	font_height hh;
	fHalfFont.GetHeight(&hh);

	int font_ascent = (int)hh.ascent;
	int font_descent =(int)hh.descent;
	int font_leading =(int)hh.leading;

	if (font_leading == 0)
		font_leading = 1;

	fFontAscent = font_ascent;
	fFontHeight = font_ascent + font_descent + font_leading + 1;

	int cursorStyle = PrefHandler::Default() == NULL ? BLOCK_CURSOR
		: PrefHandler::Default()->getCursor(PREF_CURSOR_STYLE);
	fTextBuffer->SetCursorStyle(cursorStyle);
	bool blinking = PrefHandler::Default()->getBool(PREF_BLINK_CURSOR);
	SwitchCursorBlinking(blinking);

	fBrightenAnsi = PrefHandler::Default() == NULL
		? false
		: PrefHandler::Default()->getBool(PREF_BRIGHTEN_ANSI);

	fBoldStyle = PrefHandler::Default() == NULL
		? false
		: PrefHandler::Default()->getBoldStyle(PREF_BOLD_STYLE);

	_ScrollTo(0, false);
	if (fScrollBar != NULL) {
		fScrollBar->SetSteps(fFontHeight, fFontHeight * fRows);
		_ResetScrollBarCache();
		_UpdateScrollBarRange();
	}

	// Let libghostty know the cell pixel size (needed for image placement).
	if (fShell != NULL && fShell->Ghostty() != NULL) {
		fShell->Ghostty()->Resize(fColumns, fRows, (int)fFontWidth,
			fFontHeight);
	}
}


void
TermView::SetScrollBar(BScrollBar *scrollBar)
{
	fScrollBar = scrollBar;
	if (fScrollBar != NULL) {
		fScrollBar->SetSteps(fFontHeight, fFontHeight * fRows);
		_ResetScrollBarCache();
		_UpdateScrollBarRange();
	}
}


void
TermView::SwitchCursorBlinking()
{
	bool blinkingOn = fTextBuffer->IsMode(MODE_CURSOR_BLINKING);
	if (blinkingOn) {
		if (fCursorBlinkRunner == NULL) {
			BMessage blinkMessage(kBlinkCursor);
			fCursorBlinkRunner = new (std::nothrow) BMessageRunner(
				BMessenger(this), &blinkMessage, kCursorBlinkInterval);
		}
	} else {
		// make sure the cursor becomes visible
		fCursorState = 0;
		delete fCursorBlinkRunner;
		fCursorBlinkRunner = NULL;
	}
	_InvalidateTextRect(fCursor.x, fCursor.y, fCursor.x, fCursor.y);
}


void
TermView::SwitchCursorBlinking(bool blinkingOn)
{
	if (blinkingOn) {
		fTextBuffer->SetMode(MODE_CURSOR_BLINKING);
	} else {
		fTextBuffer->ResetMode(MODE_CURSOR_BLINKING);
	}
	SwitchCursorBlinking();
}


void
TermView::Copy(BClipboard *clipboard)
{
	BAutolock _(fTextBuffer);

	if (!_HasSelection())
		return;

	BString copyStr;
	_GetSelectionText(copyStr);

	if (clipboard->Lock()) {
		BMessage *clipMsg = NULL;
		clipboard->Clear();

		if ((clipMsg = clipboard->Data()) != NULL) {
			clipMsg->AddData("text/plain", B_MIME_TYPE, copyStr.String(),
				copyStr.Length());
			clipboard->Commit();
		}
		clipboard->Unlock();
	}
}


void
TermView::Paste(BClipboard *clipboard)
{
	if (clipboard->Lock()) {
		BMessage *clipMsg = clipboard->Data();
		const char* text = NULL;
		ssize_t numBytes = 0;
		if (clipMsg->FindData("text/plain", B_MIME_TYPE,
				(const void**)&text, &numBytes) == B_OK && numBytes > 0) {
			// The encoder modifies the input in place, so work on a copy.
			char* data = (char*)malloc(numBytes);
			if (data != NULL) {
				memcpy(data, text, numBytes);
				uint8_t* encoded = (uint8_t*)malloc(numBytes + 12);
				if (encoded != NULL) {
					bool bracketed = fTextBuffer->IsMode(MODE_BRACKETED_PASTE);
					GhosttyVT* ghostty = fShell != NULL
						? fShell->Ghostty() : NULL;
					size_t encodedLen = 0;
					if (ghostty != NULL) {
						encodedLen = ghostty->EncodePaste(data, numBytes,
							bracketed, encoded, numBytes + 12);
					}
					if (encodedLen > 0)
						_WritePTY((const char*)encoded, (int32)encodedLen);
					free(encoded);
				}
				free(data);
			}
		}

		clipboard->Unlock();

		_ScrollTo(0, true);
	}
}


void
TermView::SyncClipboard()
{
	if (be_clipboard != fMouseClipboard && be_clipboard->Lock()) {
		if (fMouseClipboard->Lock()) {
			BMessage* clipMsgA = be_clipboard->Data();
			const char* text;
			ssize_t numBytes;
			if (clipMsgA->FindData("text/plain", B_MIME_TYPE,
					(const void**)&text, &numBytes) == B_OK ) {
				fMouseClipboard->Clear();
				BMessage* clipMsgB = fMouseClipboard->Data();
				clipMsgB->AddData("text/plain", B_MIME_TYPE,
					text, numBytes);
				fMouseClipboard->Commit();
			}
			fMouseClipboard->Unlock();
		}
		be_clipboard->Unlock();
	}
}


void
TermView::SelectAll()
{
	BAutolock _(fTextBuffer);

	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty != NULL) {
		GhosttySelection selection;
		if (ghostty->SelectAll(selection)) {
			ghostty->SetSelection(selection);
			ghostty->Update(fTextBuffer);
			fTextBuffer->DirtyInfo().Reset();
			_SyncSelectionFromTerminal();
			fInitialSelectionStart = fSelection.Start();
			fInitialSelectionEnd = fSelection.End();
			return;
		}
	}

	int32 totalRows = 0;
	GhosttyTerminalScrollbar bar;
	if (ghostty != NULL && ghostty->GetScrollbar(bar))
		totalRows = (int32)bar.total;
	_Select(TermPos(0, 0), TermPos(0, totalRows), false, true);
}


void
TermView::Clear()
{
	_Deselect();

	{
		BAutolock _(fTextBuffer);
		fTextBuffer->Clear(true);
	}

//debug_printf("Invalidate()\n");
	Invalidate();

	_ScrollTo(0, false);
	if (fScrollBar) {
		fScrollBar->SetRange(0, 0);
		fScrollBar->SetProportion(1);
	}
}


//! Draw region
void
TermView::_InvalidateTextRange(TermPos start, TermPos end)
{
	if (end < start)
		std::swap(start, end);

	if (start.y == end.y) {
		_InvalidateTextRect(start.x, start.y, end.x, end.y);
	} else {
		_InvalidateTextRect(start.x, start.y, fColumns, start.y);

		if (end.y - start.y > 0)
			_InvalidateTextRect(0, start.y + 1, fColumns, end.y - 1);

		_InvalidateTextRect(0, end.y, end.x, end.y);
	}
}


void
TermView::_GetArgumentsFromMessage(const BMessage* message, const char**& argv, int32& argc)
{
	type_code type;
	if (message->GetInfo("argv", &type, &argc) == B_OK) {
		argv = new const char*[argc + 1];
		int32 i = 0;
		while (message->FindString("argv", i, &argv[i]) == B_OK)
			i++;
		argv[i] = NULL;
	}
}


status_t
TermView::_AttachShell(Shell *shell, const ShellParameters& shellParameters)
{
	if (shell == NULL)
		return B_BAD_VALUE;

	status_t status = shell->Open(fRows, fColumns, shellParameters);
	if (status != B_OK)
		return status;

	fShell = shell;

	status_t result = fShell->AttachBuffer(TextBuffer());
	if (result == B_OK) {
		_PushColorsToGhostty();
		if (fShell->Ghostty() != NULL) {
			int32 cursorStyle = PrefHandler::Default() == NULL
				? BLOCK_CURSOR
				: PrefHandler::Default()->getCursor(PREF_CURSOR_STYLE);
			bool blinking = PrefHandler::Default() == NULL
				? false
				: PrefHandler::Default()->getBool(PREF_BLINK_CURSOR);
			fShell->Ghostty()->SetCursorStyle(cursorStyle, blinking);
		}
	}

	return result;
}


Shell*
TermView::_DetachShell()
{
	Shell* shell = fShell;
	fShell->DetachBuffer();
	fShell = NULL;
	return shell;
}


void
TermView::_Activate()
{
	fActive = true;
	bool blink = PrefHandler::Default()->getBool(PREF_BLINK_CURSOR);
	SwitchCursorBlinking(blink);
}


void
TermView::_Deactivate()
{
	// make sure the cursor becomes visible
	fCursorState = 0;
	_InvalidateTextRect(fCursor.x, fCursor.y, fCursor.x, fCursor.y);

	SwitchCursorBlinking(false);

	fActive = false;
}


//! Draw part of a line in the given view.
//! \a flags controls what is drawn: kDrawBackground fills the cell
//! background, kDrawText draws the glyph (and underline/overline).
void
TermView::_DrawLinePart(float x1, float y1, Attributes attr,
	char *buf, int32 width, Highlight* highlight, bool cursor, BView *inView,
	uint32 flags)
{
	if (highlight != NULL)
		attr.state = highlight->Highlighter()->AdjustTextAttributes(attr.state);

	inView->SetFont(attr.IsBold() && fBoldStyle == BOLD_USE_FONT ? &fBoldFont : &fHalfFont);

	// Set pen point
	float x2 = x1 + fFontWidth * width;
	float y2 = y1 + fFontHeight;

	rgb_color rgb_fore = fTextForeColor;
	rgb_color rgb_back = fTextBackColor;
	rgb_color rgb_under = fTextForeColor;
	rgb_color rgb_over = fTextForeColor;

	// color attribute
	if (attr.IsForeSet())
		rgb_fore = attr.ForegroundColor(fTextBuffer->Palette(), fBrightenAnsi);
	if (attr.IsBackSet())
		rgb_back = attr.BackgroundColor(fTextBuffer->Palette());
	if (attr.IsUnderSet())
		rgb_under = attr.UnderlineColor(fTextBuffer->Palette());

	// Selection check.
	if (cursor) {
		rgb_fore = fCursorForeColor;
		rgb_back = fCursorBackColor;
	} else if (highlight != NULL) {
		rgb_fore = highlight->Highlighter()->ForegroundColor();
		rgb_back = highlight->Highlighter()->BackgroundColor();
	} else {
		// Reverse attribute, either because the cell is inverted or the screen is.
		if (attr.IsInverse() != fTextBuffer->IsScreenReverseVideoMode()) {
			rgb_color rgb_tmp = rgb_fore;
			rgb_fore = rgb_back;
			rgb_back = rgb_tmp;
		}
	}

	// Fill color at Background color and set low color.
	if (flags & kDrawBackground) {
		inView->SetHighColor(rgb_back);
		inView->FillRect(BRect(x1, y1, x2 - 1, y2 - 1));
		inView->SetLowColor(rgb_back);
	}

	if (!(flags & kDrawText))
		return;

	if (attr.IsHidden())
		return;

	// underline attribute
	if (attr.IsUnder()) {
		inView->SetHighColor(rgb_under);
		switch (attr.UnderlineStyle()) {
			default:
			case SINGLE_UNDERLINE:
				inView->MovePenTo(x1, y1 + fFontAscent + 1);
				inView->StrokeLine(BPoint(x1 , y1 + fFontAscent + 1),
					BPoint(x2 , y1 + fFontAscent + 1));
				break;
			case DOUBLE_UNDERLINE:
				inView->MovePenTo(x1, y1 + fFontAscent);
				inView->StrokeLine(BPoint(x1 , y1 + fFontAscent),
					BPoint(x2 , y1 + fFontAscent));
				inView->MovePenTo(x1, y1 + fFontAscent + 2);
				inView->StrokeLine(BPoint(x1 , y1 + fFontAscent + 2),
					BPoint(x2 , y1 + fFontAscent + 2));
				break;
			case CURLY_UNDERLINE:
			{
				inView->MovePenTo(x1, y1 + fFontAscent + 1);
				bool up = true;
				for (float x = x1; x < x2; x += 3) {
					inView->StrokeLine(BPoint(x, y1 + fFontAscent + (up ? 0 : 2)),
						BPoint(std::min(x + 2, x2), y1 + fFontAscent + (up ? 2 : 0)));
					up = !up;
				}
				break;
			}
			case DOTTED_UNDERLINE:
			{
				inView->MovePenTo(x1, y1 + fFontAscent + 1);
				for (float x = x1; x < x2; x += 4) {
					inView->StrokeLine(BPoint(x, y1 + fFontAscent + 1),
						BPoint(std::min(x, x2), y1 + fFontAscent + 1));
				}
				break;
			}
			case DASHED_UNDERLINE:
			{
				inView->MovePenTo(x1, y1 + fFontAscent + 1);
				for (float x = x1; x < x2; x += 5) {
					inView->StrokeLine(BPoint(x, y1 + fFontAscent + 1),
						BPoint(std::min(x + 2, x2), y1 + fFontAscent + 1));
				}
				break;
			}
		}
	}

	// overline attribute
	if (attr.IsOver()) {
		inView->SetHighColor(rgb_over);
		inView->MovePenTo(x1, y1);
		inView->StrokeLine(BPoint(x1 , y1), BPoint(x2 , y1));
	}

	inView->SetHighColor(rgb_fore);

	// Draw character.
	if (attr.IsBold()) {
		if (fBoldStyle == BOLD_SIMULATED) {
			inView->MovePenTo(x1 - 1, y1 + fFontAscent - 1);
			inView->DrawString((char *)buf);
			inView->SetDrawingMode(B_OP_BLEND);
		}
	}

	inView->MovePenTo(x1, y1 + fFontAscent);
	inView->DrawString((char *)buf);
	inView->SetDrawingMode(B_OP_COPY);
}


/*!	Caller must have locked fTextBuffer.
*/
void
TermView::_DrawCursor()
{
	BRect rect(fFontWidth * fCursor.x, _LineOffset(fCursor.y), 0, 0);
	rect.right = rect.left + fFontWidth - 1;
	rect.bottom = rect.top + fFontHeight - 1;

	UTF8Char character;
	Attributes attr;

	bool cursorVisible = _IsCursorVisible();
	int32 cursorStyle = fTextBuffer->CursorStyle();

	if (cursorVisible) {
		switch (cursorStyle) {
			case UNDERLINE_CURSOR:
				rect.top = rect.bottom - 2;
				break;
			case IBEAM_CURSOR:
				rect.right = rect.left + 1;
				break;
			case BLOCK_CURSOR:
			default:
				break;
		}
	}

	Highlight* highlight = _CheckHighlightRegion(TermPos(fCursor.x, fCursor.y));
	if (fTextBuffer->GetChar(fCursor.y, fCursor.x,
			character, attr) == A_CHAR
			&& (fTextBuffer->CursorStyle() == BLOCK_CURSOR || !cursorVisible)) {

		int32 width = attr.IsWidth() ? FULL_WIDTH : HALF_WIDTH;
		char buffer[5];
		int32 bytes = UTF8Char::ByteCount(character.bytes[0]);
		memcpy(buffer, character.bytes, bytes);
		buffer[bytes] = '\0';

		_DrawLinePart(fCursor.x * fFontWidth, (int32)rect.top, attr, buffer,
			width, highlight, cursorVisible, this);
	} else {
		if (highlight != NULL)
			SetHighColor(highlight->Highlighter()->BackgroundColor());
		else if (cursorVisible)
			SetHighColor(fCursorBackColor );
		else {
			uint32 count = 0;
			rgb_color rgb_back = fTextBackColor;
			fTextBuffer->GetCellAttributes(fCursor.y, fCursor.x, attr, count);

			if (attr.IsBackSet())
				rgb_back = attr.BackgroundColor(fTextBuffer->Palette());

			SetHighColor(rgb_back);
		}

		if (attr.IsWidth() && cursorStyle != IBEAM_CURSOR)
			rect.right += fFontWidth;
		if (Window()->IsActive() && IsFocus()) {
			FillRect(rect);
		} else {
			StrokeRect(rect);
		}
	}
}


bool
TermView::_IsCursorVisible() const
{
	return !fTextBuffer->IsMode(MODE_CURSOR_HIDDEN) && fCursorState < kCursorVisibleIntervals;
}


void
TermView::_ClearImageCache()
{
	if (fImageCache != NULL) {
		for (int32 i = 0; i < fImageCacheCount; i++)
			delete fImageCache[i].bitmap;
		delete[] fImageCache;
	}
	fImageCache = NULL;
	fImageCacheCount = 0;
}


BBitmap*
TermView::_ImageBitmapFor(GhosttyVT* ghostty, int32 imageID, uint64 generation)
{
	for (int32 i = 0; i < fImageCacheCount; i++) {
		if (fImageCache[i].imageID == imageID
			&& fImageCache[i].generation == generation) {
			return fImageCache[i].bitmap;
		}
	}

	const uint8_t* pixels = NULL;
	int32 width = 0, height = 0, format = 0;
	if (!ghostty->ReadImagePixels((uint32_t)imageID, &pixels, width, height,
			format, NULL)
		|| pixels == NULL || width <= 0 || height <= 0) {
		return NULL;
	}

	BBitmap* bitmap = new(std::nothrow) BBitmap(
		BRect(0, 0, width - 1, height - 1), B_RGB32);
	if (bitmap == NULL)
		return NULL;
	if (bitmap->InitCheck() != B_OK) {
		delete bitmap;
		return NULL;
	}

	uint8_t* bits = (uint8_t*)bitmap->Bits();
	int32 bpr = bitmap->BytesPerRow();

	if (format == GHOSTTY_KITTY_IMAGE_FORMAT_RGB) {
		for (int32 y = 0; y < height; y++) {
			const uint8_t* src = pixels + (size_t)y * width * 3;
			uint8_t* dst = bits + (size_t)y * bpr;
			for (int32 x = 0; x < width; x++) {
				dst[0] = src[2];
				dst[1] = src[1];
				dst[2] = src[0];
				dst[3] = 0xFF;
				src += 3;
				dst += 4;
			}
		}
	} else if (format == GHOSTTY_KITTY_IMAGE_FORMAT_RGBA) {
		for (int32 y = 0; y < height; y++) {
			const uint8_t* src = pixels + (size_t)y * width * 4;
			uint8_t* dst = bits + (size_t)y * bpr;
			for (int32 x = 0; x < width; x++) {
				uint8_t r = src[0], g = src[1], b = src[2], a = src[3];
				// Haiku's B_RGB32 alpha byte expects premultiplied values.
				dst[0] = (uint8_t)(b * a / 255);
				dst[1] = (uint8_t)(g * a / 255);
				dst[2] = (uint8_t)(r * a / 255);
				dst[3] = a;
				src += 4;
				dst += 4;
			}
		}
	} else if (format == GHOSTTY_KITTY_IMAGE_FORMAT_GRAY) {
		for (int32 y = 0; y < height; y++) {
			const uint8_t* src = pixels + (size_t)y * width;
			uint8_t* dst = bits + (size_t)y * bpr;
			for (int32 x = 0; x < width; x++) {
				uint8_t v = src[x];
				dst[0] = v; dst[1] = v; dst[2] = v; dst[3] = 0xFF;
				dst += 4;
			}
		}
	} else if (format == GHOSTTY_KITTY_IMAGE_FORMAT_GRAY_ALPHA) {
		for (int32 y = 0; y < height; y++) {
			const uint8_t* src = pixels + (size_t)y * width * 2;
			uint8_t* dst = bits + (size_t)y * bpr;
			for (int32 x = 0; x < width; x++) {
				uint8_t v = src[0], a = src[1];
				uint8_t pv = (uint8_t)(v * a / 255);
				dst[0] = pv; dst[1] = pv; dst[2] = pv; dst[3] = a;
				src += 2;
				dst += 4;
			}
		}
	} else {
		delete bitmap;
		return NULL;
	}

	if (fImageCacheCount >= kImageCacheMax) {
		delete bitmap;
		return NULL;
	}

	ImageCacheEntry* newCache = new(std::nothrow)
		ImageCacheEntry[fImageCacheCount + 1];
	if (newCache == NULL) {
		delete bitmap;
		return NULL;
	}
	for (int32 i = 0; i < fImageCacheCount; i++)
		newCache[i] = fImageCache[i];
	newCache[fImageCacheCount].imageID = imageID;
	newCache[fImageCacheCount].generation = generation;
	newCache[fImageCacheCount].bitmap = bitmap;
	delete[] fImageCache;
	fImageCache = newCache;
	fImageCacheCount++;

	return bitmap;
}


void
TermView::_DrawImages(int32 layer)
{
	const TerminalImagePlacement* placements = fTextBuffer->Images();
	int32 count = fTextBuffer->ImageCount();
	if (placements == NULL || count <= 0)
		return;

	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return;

	// Order this layer's placements by z (small list, insertion sort).
	int32 order[kMaxImagePlacements];
	int32 orderCount = 0;
	for (int32 i = 0; i < count && i < kMaxImagePlacements; i++) {
		if (placements[i].layer == layer)
			order[orderCount++] = i;
	}

	for (int32 i = 1; i < orderCount; i++) {
		int32 current = order[i];
		int32 j = i - 1;
		while (j >= 0 && placements[order[j]].z > placements[current].z) {
			order[j + 1] = order[j];
			j--;
		}
		order[j + 1] = current;
	}

	for (int32 k = 0; k < orderCount; k++) {
		const TerminalImagePlacement& p = placements[order[k]];
		if (p.pixelWidth <= 0 || p.pixelHeight <= 0
			|| p.sourceWidth <= 0 || p.sourceHeight <= 0) {
			continue;
		}

		BBitmap* bitmap = _ImageBitmapFor(ghostty, p.imageID, p.generation);
		if (bitmap == NULL)
			continue;

		float left = fFontWidth * p.viewportCol + p.cellOffsetX;
		float top = _LineOffset(p.viewportRow) + p.cellOffsetY;
		BRect dst(left, top, left + p.pixelWidth - 1,
			top + p.pixelHeight - 1);

		BRect src(p.sourceX, p.sourceY,
			p.sourceX + p.sourceWidth - 1,
			p.sourceY + p.sourceHeight - 1);
		BRect bitmapBounds = bitmap->Bounds();
		if (src.left < bitmapBounds.left) src.left = bitmapBounds.left;
		if (src.top < bitmapBounds.top) src.top = bitmapBounds.top;
		if (src.right > bitmapBounds.right) src.right = bitmapBounds.right;
		if (src.bottom > bitmapBounds.bottom) src.bottom = bitmapBounds.bottom;
		if (src.Width() < 1 || src.Height() < 1)
			continue;

		SetDrawingMode(B_OP_ALPHA);
		DrawBitmap(bitmap, src, dst);
		SetDrawingMode(B_OP_COPY);
	}
}


void
TermView::_PruneImageCache()
{
	if (fImageCacheCount == 0)
		return;

	const TerminalImagePlacement* placements = fTextBuffer->Images();
	int32 count = fTextBuffer->ImageCount();

	int32 keep = 0;
	for (int32 i = 0; i < fImageCacheCount; i++) {
		bool used = false;
		for (int32 j = 0; j < count; j++) {
			if (placements[j].imageID == fImageCache[i].imageID
				&& placements[j].generation == fImageCache[i].generation) {
				used = true;
				break;
			}
		}
		if (used) {
			if (keep != i)
				fImageCache[keep] = fImageCache[i];
			keep++;
		} else {
			delete fImageCache[i].bitmap;
		}
	}
	fImageCacheCount = keep;
	if (fImageCacheCount == 0) {
		delete[] fImageCache;
		fImageCache = NULL;
	}
}


void
TermView::_BlinkCursor()
{
	bool wasVisible = _IsCursorVisible();

	if (!wasVisible && fInline && fInline->IsActive())
		return;

	bigtime_t now = system_time();
	if (Window()->IsActive() && now - fLastActivityTime >= kCursorBlinkInterval)
		fCursorState = (fCursorState + 1) % kCursorBlinkIntervals;
	else
		fCursorState = 0;

	if (wasVisible != _IsCursorVisible())
		_InvalidateTextRect(fCursor.x, fCursor.y, fCursor.x, fCursor.y);
}


void
TermView::_ActivateCursor(bool invalidate)
{
	fLastActivityTime = system_time();
	if (invalidate && fCursorState != 0)
		_BlinkCursor();
	else
		fCursorState = 0;
}


//! Update scroll bar range and knob size.
void
TermView::_UpdateScrollBarRange()
{
	if (fScrollBar == NULL)
		return;

	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return;

	GhosttyTerminalScrollbar bar;
	if (!ghostty->GetScrollbar(bar))
		return;

	if (bar.total == fScrollTotal && bar.offset == fScrollTop
		&& bar.len == fScrollLen) {
		return;
	}
	fScrollTotal = bar.total;
	fScrollTop = bar.offset;
	fScrollLen = bar.len;

	// Scrollbar values are in pixels: 0 is the bottom (active area) and
	// -(total - len) * fFontHeight is the top of the scrollback.
	size_t maxRow = bar.total > bar.len ? bar.total - bar.len : 0;
	float maxOffset = -(float)maxRow * fFontHeight;
	float totalHeight = (float)bar.total * fFontHeight;
	float viewHeight = (float)bar.len * fFontHeight;

	fScrollBar->SetRange(maxOffset, 0);
	if (totalHeight > 0)
		fScrollBar->SetProportion(viewHeight / totalHeight);

	size_t rowsFromBottom = maxRow > bar.offset ? maxRow - bar.offset : 0;
	float value = -(float)rowsFromBottom * fFontHeight;
	if (value != fScrollBar->Value()) {
		// Keep our scroll value in sync first so the resulting ScrollTo()
		// call is a no-op (the terminal's viewport is already there).
		fScrollOffset = value;
		fScrollBar->SetValue(value);
	}
}


void
TermView::_ResetScrollBarCache()
{
	fScrollTotal = (uint64)-1;
	fScrollTop = (uint64)-1;
	fScrollLen = (uint64)-1;
}


//!	Handler for SIGWINCH
void
TermView::_UpdateSIGWINCH()
{
	if (fFrameResized) {
		fShell->UpdateWindowSize(fRows, fColumns);
		fFrameResized = false;
	}
}


void
TermView::AttachedToWindow()
{
	fMouseButtons = 0;

	_UpdateModifiers();

	// update the terminal size because it may have changed while the TermView
	// was detached from the window. On such conditions FrameResized was not
	// called when the resize occured
	SetTermSize(Bounds(), true);
	MakeFocus(true);
	if (fScrollBar) {
		fScrollBar->SetSteps(fFontHeight, fFontHeight * fRows);
		_UpdateScrollBarRange();
	}

	BMessenger thisMessenger(this);

	BMessage message(kUpdateSigWinch);
	fWinchRunner = new (std::nothrow) BMessageRunner(thisMessenger,
		&message, 500000);

	{
		TextBufferSyncLocker _(this);
		fTextBuffer->SetListener(thisMessenger);
		_SynchronizeWithTextBuffer(0, -1);
	}

	be_clipboard->StartWatching(thisMessenger);
}


void
TermView::DetachedFromWindow()
{
	be_clipboard->StopWatching(BMessenger(this));

	 _NextState(fDefaultState);

	delete fWinchRunner;
	fWinchRunner = NULL;

	delete fCursorBlinkRunner;
	fCursorBlinkRunner = NULL;

	delete fResizeRunner;
	fResizeRunner = NULL;

	{
		BAutolock _(fTextBuffer);
		fTextBuffer->UnsetListener();
	}
}


void
TermView::_DrawRows(int32 x1, int32 y1, int32 x2, int32 y2, uint32 flags)
{
	if (x1 > x2 || y1 > y2)
		return;

	Attributes attr;

	for (int32 j = y1; j <= y2; j++) {
		int32 k = x1;
		char buf[fColumns * 4 + 1];

		if (fTextBuffer->IsFullWidthChar(j, k))
			k--;

		if (k < 0)
			k = 0;

		for (int32 i = k; i <= x2;) {
			int32 lastColumn = x2;
			Highlight* highlight = _CheckHighlightRegion(j, i, lastColumn);
				// This will clip lastColumn to the selection start or end
				// to ensure the selection is not drawn at the same time as
				// something else
			int32 count = fTextBuffer->GetString(j, i,
				lastColumn, buf, attr);

			if (count == 0) {
				if (flags & kDrawBackground) {
					// No chars to draw : we just fill the rectangle with
					// the back color of the last char at the left
					int nextColumn = lastColumn + 1;
					BRect rect(fFontWidth * i, _LineOffset(j),
						fFontWidth * nextColumn - 1, 0);
					rect.bottom = rect.top + fFontHeight - 1;

					rgb_color rgb_back = highlight != NULL
						? highlight->Highlighter()->BackgroundColor()
						: fTextBuffer->IsScreenReverseVideoMode()
							? fTextForeColor : fTextBackColor;

					uint32 nextCount = 0;
					fTextBuffer->GetCellAttributes(j, i, attr, nextCount);
					rect.right = rect.left + fFontWidth * nextCount - 1;
					nextColumn = i + nextCount;

					if (attr.IsBackSet())
						rgb_back = fTextBuffer->IsScreenReverseVideoMode()
							? attr.BackgroundColor(fTextBuffer->Palette())
							: attr.ForegroundColor(fTextBuffer->Palette());

					SetHighColor(rgb_back);
					FillRect(rect);

					// Go on to the next block
					i = nextColumn;
					continue;
				}

				// No background pass: skip to the next block.
				uint32 nextCount = 0;
				fTextBuffer->GetCellAttributes(j, i, attr, nextCount);
				i += nextCount > 0 ? nextCount : 1;
				continue;
			}

			// Note: full-width characters GetString()-ed always
			// with count 1, so this hardcoding is safe. From the other
			// side - drawing the whole string with one call render the
			// characters not aligned to cells grid - that looks much more
			// inaccurate for full-width strings than for half-width ones.
			if (attr.IsWidth())
				count = FULL_WIDTH;

			_DrawLinePart(fFontWidth * i, (int32)_LineOffset(j),
				attr, buf, count, highlight, false, this, flags);
			i += count;
		}
	}
}


void
TermView::Draw(BRect updateRect)
{
	int32 x1 = (int32)(updateRect.left / fFontWidth);
	int32 x2 = std::min((int)(updateRect.right / fFontWidth), fColumns - 1);

	int32 y1 = _LineAt(updateRect.top);
	int32 y2 = std::min(_LineAt(updateRect.bottom), (int32)fRows - 1);

	// clear the area to the right of the line ends
	if (y1 <= y2) {
		float clearLeft = fColumns * fFontWidth;
		if (clearLeft <= updateRect.right) {
			BRect rect(clearLeft, updateRect.top, updateRect.right,
				updateRect.bottom);
			SetHighColor(fTextBuffer->IsScreenReverseVideoMode() ? fTextForeColor : fTextBackColor);
			FillRect(rect);
		}
	}

	// clear the area below the last line
	if (y2 == fRows - 1) {
		float clearTop = _LineOffset(fRows);
		if (clearTop <= updateRect.bottom) {
			BRect rect(updateRect.left, clearTop, updateRect.right,
				updateRect.bottom);
			SetHighColor(fTextBuffer->IsScreenReverseVideoMode() ? fTextForeColor : fTextBackColor);
			FillRect(rect);
		}
	}

	// Draw in layer order: below-background images, cell backgrounds,
	// below-text images, text, above-text images.
	_DrawImages(GHOSTTY_IMAGE_LAYER_BELOW_BACKGROUND);

	_DrawRows(x1, y1, x2, y2, kDrawBackground);

	_DrawImages(GHOSTTY_IMAGE_LAYER_BELOW_TEXT);

	_DrawRows(x1, y1, x2, y2, kDrawText);

	_DrawImages(GHOSTTY_IMAGE_LAYER_ABOVE_TEXT);
	_PruneImageCache();

	if (fInline && fInline->IsActive())
		_DrawInlineMethodString();

	if (fCursor >= TermPos(x1, y1) && fCursor <= TermPos(x2, y2))
		_DrawCursor();
}


void
TermView::_DoPrint(BRect updateRect)
{
#if 0
	uint32 attr;
	uchar buf[1024];

	const int numLines = (int)((updateRect.Height()) / fFontHeight);

	int y1 = (int)(updateRect.top) / fFontHeight;
	y1 = y1 -(fScrBufSize - numLines * 2);
	if (y1 < 0)
		y1 = 0;

	const int y2 = y1 + numLines -1;

	const int x1 = (int)(updateRect.left) / fFontWidth;
	const int x2 = (int)(updateRect.right) / fFontWidth;

	for (int j = y1; j <= y2; j++) {
		// If(x1, y1) Buffer is in string full width character,
		// alignment start position.

		int k = x1;
		if (fTextBuffer->IsFullWidthChar(j, k))
			k--;

		if (k < 0)
			k = 0;

		for (int i = k; i <= x2;) {
			int count = fTextBuffer->GetString(j, i, x2, buf, &attr);
			if (count < 0) {
				i += abs(count);
				continue;
			}

			_DrawLinePart(fFontWidth * i, fFontHeight * j,
				attr, buf, count, false, false, this);
			i += count;
		}
	}
#endif	// 0
}


void
TermView::WindowActivated(bool active)
{
	BView::WindowActivated(active);
	if (active && IsFocus()) {
		if (!fActive)
			_Activate();
	} else {
		if (fActive)
			_Deactivate();
	}

	_UpdateModifiers();

	fActiveState->WindowActivated(active);
}


void
TermView::MakeFocus(bool focusState)
{
	BView::MakeFocus(focusState);

	if (focusState && Window() && Window()->IsActive()) {
		if (!fActive)
			_Activate();
	} else {
		if (fActive)
			_Deactivate();
	}
}


void
TermView::KeyDown(const char *bytes, int32 numBytes)
{
	_UpdateModifiers();

	fActiveState->KeyDown(bytes, numBytes);
}


void
TermView::FrameResized(float width, float height)
{
//debug_printf("TermView::FrameResized(%f, %f)\n", width, height);
	int32 columns = (int32)((width + 1) / fFontWidth);
	int32 rows = (int32)((height + 1) / fFontHeight);

	if (columns == fColumns && rows == fRows)
		return;

	bool hasResizeView = fResizeRunner != NULL;
	if (!hasResizeView) {
		// show the current size in a view
		fResizeView = new BStringView(BRect(100, 100, 300, 140), "size", "");
		fResizeView->SetAlignment(B_ALIGN_CENTER);
		fResizeView->SetFont(be_bold_font);
		fResizeView->SetViewColor(fTextBackColor);
		fResizeView->SetLowColor(fTextBackColor);
		fResizeView->SetHighColor(fTextForeColor);

		BMessage message(MSG_REMOVE_RESIZE_VIEW_IF_NEEDED);
		fResizeRunner = new(std::nothrow) BMessageRunner(BMessenger(this),
			&message, 25000LL);
	}

	BString text;
	text.SetToFormat("%" B_PRId32 " × %" B_PRId32, columns, rows);
	fResizeView->SetText(text.String());
	fResizeView->GetPreferredSize(&width, &height);
	fResizeView->ResizeTo(width * 1.5, height * 1.5);
	fResizeView->MoveTo((Bounds().Width() - fResizeView->Bounds().Width()) / 2,
		(Bounds().Height()- fResizeView->Bounds().Height()) / 2);
	if (!hasResizeView && fResizeViewDisableCount < 1)
		AddChild(fResizeView);

	if (fResizeViewDisableCount > 0)
		fResizeViewDisableCount--;

	SetTermSize(rows, columns, true);
}


void
TermView::MessageReceived(BMessage *message)
{
	if (fActiveState->MessageReceived(message))
		return;

	entry_ref ref;
	const char *ctrl_l = "\x0c";

	// first check for any dropped message
	if (message->WasDropped() && (message->what == B_SIMPLE_DATA
			|| message->what == B_MIME_DATA)) {
		char *text;
		ssize_t numBytes;
		//rgb_color *color;

		int32 i = 0;

		if (message->FindRef("refs", i++, &ref) == B_OK) {
			// first check if secondary mouse button is pressed
			int32 buttons = 0;
			message->FindInt32("buttons", &buttons);

			if (buttons == B_SECONDARY_MOUSE_BUTTON) {
				// start popup menu
				_SecondaryMouseButtonDropped(message);
				return;
			}

			_DoFileDrop(ref);

			while (message->FindRef("refs", i++, &ref) == B_OK) {
				_WritePTY(" ", 1);
				_DoFileDrop(ref);
			}
			return;
		} else if (message->FindData("text/plain", B_MIME_TYPE,
				(const void **)&text, &numBytes) == B_OK) {
			_WritePTY(text, numBytes);
			return;
		}
	}

	switch (message->what) {
		case B_SIMPLE_DATA:
		case B_REFS_RECEIVED:
		{
			// handle refs if they weren't dropped
			int32 i = 0;
			if (message->FindRef("refs", i++, &ref) == B_OK) {
				_DoFileDrop(ref);

				while (message->FindRef("refs", i++, &ref) == B_OK) {
					_WritePTY(" ", 1);
					_DoFileDrop(ref);
				}
			} else
				BView::MessageReceived(message);
			break;
		}

		case B_COPY:
			Copy(be_clipboard);
			break;

		case B_PASTE:
		{
			int32 code;
			if (message->FindInt32("index", &code) == B_OK)
				Paste(be_clipboard);
			break;
		}

		case B_CLIPBOARD_CHANGED:
			// This message originates from the system clipboard. Overwrite
			// the contents of the mouse clipboard with the ones from the
			// system clipboard, in case it contains text data.
			SyncClipboard();
			break;

		case B_SELECT_ALL:
			SelectAll();
			break;

		case B_SET_PROPERTY:
		{
			int32 i;
			int32 encodingID;
			BMessage specifier;
			if (message->GetCurrentSpecifier(&i, &specifier) == B_OK
				&& strcmp("encoding",
					specifier.FindString("property", i)) == 0) {
				message->FindInt32 ("data", &encodingID);
				SetEncoding(encodingID);
				message->SendReply(B_REPLY);
			} else {
				BView::MessageReceived(message);
			}
			break;
		}

		case B_GET_PROPERTY:
		{
			int32 i;
			BMessage specifier;
			if (message->GetCurrentSpecifier(&i, &specifier) == B_OK) {
				if (strcmp("encoding",
					specifier.FindString("property", i)) == 0) {
					BMessage reply(B_REPLY);
					reply.AddInt32("result", Encoding());
					message->SendReply(&reply);
				} else if (strcmp("tty",
					specifier.FindString("property", i)) == 0) {
					BMessage reply(B_REPLY);
					reply.AddString("result", TerminalName());
					message->SendReply(&reply);
				} else
					BView::MessageReceived(message);
			} else
				BView::MessageReceived(message);
			break;
		}

		case B_EXECUTE_PROPERTY:
		{
			int32 i;
			BMessage specifier;
			if (message->GetCurrentSpecifier(&i, &specifier) == B_OK
				&& strcmp("command",
					specifier.FindString("property", i)) == 0) {

				Shell* shell = _DetachShell();
				shell->Close();

				int32 argc = 0;
				const char** argv = NULL;
				_GetArgumentsFromMessage(message, argv, argc);

				if (message->GetBool("clear", false))
					Clear();

				ShellParameters shellParameters(argc, argv);
				shellParameters.SetEncoding(fEncoding);
				_AttachShell(shell, shellParameters);

				delete[] argv;

				message->SendReply(B_REPLY);
			} else {
				BView::MessageReceived(message);
			}
			break;
		}

		case B_MODIFIERS_CHANGED:
		{
			_UpdateModifiers();
			break;
		}

		case B_INPUT_METHOD_EVENT:
		{
			int32 opcode;
			if (message->FindInt32("be:opcode", &opcode) == B_OK) {
				switch (opcode) {
					case B_INPUT_METHOD_STARTED:
					{
						BMessenger messenger;
						if (message->FindMessenger("be:reply_to",
								&messenger) == B_OK) {
							fInline = new (std::nothrow)
								InlineInput(messenger);
						}
						break;
					}

					case B_INPUT_METHOD_STOPPED:
						delete fInline;
						fInline = NULL;
						break;

					case B_INPUT_METHOD_CHANGED:
						if (fInline != NULL)
							_HandleInputMethodChanged(message);
						break;

					case B_INPUT_METHOD_LOCATION_REQUEST:
						if (fInline != NULL)
							_HandleInputMethodLocationRequest();
						break;

					default:
						break;
				}
			}
			break;
		}

		case B_MOUSE_WHEEL_CHANGED:
		{
			BAutolock locker(fTextBuffer);
			bool alternateScroll = fTextBuffer->IsMode(MODE_ALTERNATE_SCROLL);
			float deltaY = 0;
			bool alternateScreenActive = fTextBuffer->IsAlternateScreenActive();
			bool mouseOff = !fTextBuffer->IsMouseTracking();
			locker.Unlock();

			if (mouseOff && alternateScroll && alternateScreenActive
				&& message->FindFloat("be:wheel_delta_y", &deltaY) == B_OK && deltaY != 0) {
				// We are in alternative screen mode and have a vertical delta
				// we can work with -- emulate scrolling via terminal escape
				// sequences.

				// scroll pagewise, if one of Option, Command, or Control is
				// pressed
				int32 steps;
				const char* stepString;
				if ((modifiers() & B_SHIFT_KEY) != 0) {
					// pagewise
					stepString = deltaY > 0
						? PAGE_DOWN_KEY_CODE : PAGE_UP_KEY_CODE;
					steps = abs((int)deltaY);
				} else {
					// three lines per step
					stepString = deltaY > 0
						? DOWN_ARROW_KEY_CODE : UP_ARROW_KEY_CODE;
					steps = 3 * abs((int)deltaY);
				}

				// We want to do only a single write(), so compose a string
				// repeating the sequence as often as required by the delta.
				BString toWrite;
				for (int32 i = 0; i <steps; i++)
					toWrite << stepString;

				_WritePTY(toWrite.String(), toWrite.Length());
			} else if (!mouseOff
				&& message->FindFloat("be:wheel_delta_y", &deltaY) == B_OK && deltaY != 0) {
				// The application has requested mouse events, encode wheel up/down and pass along.
				BPoint where;
				uint32 buttons;
				GetMouse(&where, &buttons, false);
				_UpdateModifiers();
				_SendMouseEvent(where, buttons, modifiers(), false, false,
					deltaY > 0 ? MOUSE_WHEEL_DOWN : MOUSE_WHEEL_UP);
				fMouseButtons = buttons;
				fLastClickPoint = where;
			} else {
				// let the BView's implementation handle the standard scrolling
				BView::MessageReceived(message);
			}

			break;
		}

		case MENU_CLEAR_ALL:
			Clear();
			fShell->Write(ctrl_l, 1);
			break;
		case kBlinkCursor:
			_BlinkCursor();
			break;
		case kUpdateSigWinch:
			_UpdateSIGWINCH();
			break;
		case kSecondaryMouseDropAction:
			_DoSecondaryMouseDropAction(message);
			break;
		case MSG_TERMINAL_BUFFER_CHANGED:
		{
			TextBufferSyncLocker _(this);
			if (fShell != NULL && fShell->Ghostty() != NULL)
				fShell->Ghostty()->Update(fTextBuffer);
			_SynchronizeWithTextBuffer(0, -1);
			break;
		}
		case MSG_SET_TERMINAL_TITLE:
		{
			const char* title;
			if (message->FindString("title", &title) == B_OK) {
				if (fListener != NULL)
					fListener->SetTermViewTitle(this, title);
			}
			break;
		}
		case MSG_SET_TERMINAL_COLORS:
		{
			int32 count  = 0;
			if (message->FindInt32("count", &count) != B_OK)
				break;
			bool dynamic  = false;
			if (message->FindBool("dynamic", &dynamic) != B_OK)
				break;
			for (int i = 0; i < count; i++) {
				uint8 index = 0;
				if (message->FindUInt8("index", i, &index) != B_OK)
					break;

				ssize_t bytes = 0;
				rgb_color* color = 0;
				if (message->FindData("color", B_RGB_COLOR_TYPE,
							i, (const void**)&color, &bytes) != B_OK)
					break;
				SetTermColor(index, *color, dynamic);
			}
			break;
		}
		case MSG_RESET_TERMINAL_COLORS:
		{
			int32 count  = 0;
			if (message->FindInt32("count", &count) != B_OK)
				break;
			bool dynamic  = false;
			if (message->FindBool("dynamic", &dynamic) != B_OK)
				break;
			for (int i = 0; i < count; i++) {
				uint8 index = 0;
				if (message->FindUInt8("index", i, &index) != B_OK)
					break;

				SetTermColor(index,
					TermApp::DefaultPalette()[index], dynamic);
			}
			break;
		}
		case MSG_GET_TERMINAL_COLOR:
		{
			uint8 index = 0;
			if (message->FindUInt8("index", &index) != B_OK)
				break;
			rgb_color color;
			status_t status = GetTermColor(index, &color);
			if (status == B_OK) {
				BString reply;
				reply.SetToFormat("\033]%u;rgb:%02x/%02x/%02x\033\\",
					index, color.red, color.green, color.blue);
				fShell->Write(reply.String(), reply.Length());
			}
			break;
		}
		case MSG_SET_CURSOR_STYLE:
		{
			SwitchCursorBlinking();
			break;
		}
		case MSG_REMOVE_RESIZE_VIEW_IF_NEEDED:
		{
			BPoint point;
			uint32 buttons;
			GetMouse(&point, &buttons, false);
			if (buttons != 0)
				break;

			if (fResizeView != NULL) {
				fResizeView->RemoveSelf();
				delete fResizeView;
				fResizeView = NULL;
			}
			delete fResizeRunner;
			fResizeRunner = NULL;
			break;
		}

		case MSG_QUIT_TERMNAL:
		{
			int32 reason;
			if (message->FindInt32("reason", &reason) != B_OK)
				reason = 0;
			if (fListener != NULL)
				fListener->NotifyTermViewQuit(this, reason);
			break;
		}
		default:
			BView::MessageReceived(message);
			break;
	}
}


status_t
TermView::GetSupportedSuites(BMessage* message)
{
	BPropertyInfo propInfo(sPropList);
	message->AddString("suites", "suite/vnd.naan-termview");
	message->AddFlat("messages", &propInfo);
	return BView::GetSupportedSuites(message);
}


void
TermView::ScrollTo(BPoint where)
{
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return;

	GhosttyTerminalScrollbar bar;
	if (!ghostty->GetScrollbar(bar))
		return;

	// Scrollbar values are in pixels: 0 is the bottom, negative values
	// scroll up. Quantize to whole lines and clamp to the scrollable range.
	size_t maxRow = bar.total > bar.len ? bar.total - bar.len : 0;
	float maxOffset = -(float)maxRow * fFontHeight;
	float y = where.y;
	if (y > 0)
		y = 0;
	if (y < maxOffset)
		y = maxOffset;
	int32 rowsFromBottom = (int32)(y / fFontHeight);
	y = (float)rowsFromBottom * fFontHeight;
	if (y == fScrollOffset)
		return;

	fScrollOffset = y;

	size_t row = (size_t)((int32)maxRow + rowsFromBottom);
	if (row == bar.offset)
		return;

	ghostty->ScrollViewport(GHOSTTY_TERMINAL_SCROLL_VIEWPORT_ROW,
		(intptr_t)row);

	// The whole viewport changed: rebuild the buffer from the render state
	// and redraw everything.
	TextBufferSyncLocker _(this);
	ghostty->Update(fTextBuffer);
	fTextBuffer->DirtyInfo().Reset();
	Invalidate();
	_UpdateScrollBarRange();
	fCursor = fTextBuffer->Cursor();
	_ActivateCursor(false);
	fVisibleTextBufferChanged = true;
}


void
TermView::TargetedByScrollView(BScrollView *scrollView)
{
	BView::TargetedByScrollView(scrollView);

	SetScrollBar(scrollView ? scrollView->ScrollBar(B_VERTICAL) : NULL);
}


BHandler*
TermView::ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier,
	int32 what, const char* property)
{
	BHandler* target = this;
	BPropertyInfo propInfo(sPropList);
	if (propInfo.FindMatch(message, index, specifier, what, property) < B_OK) {
		target = BView::ResolveSpecifier(message, index, specifier, what,
			property);
	}

	return target;
}


void
TermView::_SecondaryMouseButtonDropped(BMessage* message)
{
	// Launch menu to choose what is to do with the message data
	BPoint point;
	if (message->FindPoint("_drop_point_", &point) != B_OK)
		return;

	BMessage* insertMessage = new BMessage(*message);
	insertMessage->what = kSecondaryMouseDropAction;
	insertMessage->AddInt8("action", kInsert);

	BMessage* cdMessage = new BMessage(*message);
	cdMessage->what = kSecondaryMouseDropAction;
	cdMessage->AddInt8("action", kChangeDirectory);

	BMessage* lnMessage = new BMessage(*message);
	lnMessage->what = kSecondaryMouseDropAction;
	lnMessage->AddInt8("action", kLinkFiles);

	BMessage* mvMessage = new BMessage(*message);
	mvMessage->what = kSecondaryMouseDropAction;
	mvMessage->AddInt8("action", kMoveFiles);

	BMessage* cpMessage = new BMessage(*message);
	cpMessage->what = kSecondaryMouseDropAction;
	cpMessage->AddInt8("action", kCopyFiles);

	BMenuItem* insertItem = new BMenuItem(
		B_TRANSLATE("Insert path"), insertMessage);
	BMenuItem* cdItem = new BMenuItem(
		B_TRANSLATE("Change directory"), cdMessage);
	BMenuItem* lnItem = new BMenuItem(
		B_TRANSLATE("Create link here"), lnMessage);
	BMenuItem* mvItem = new BMenuItem(B_TRANSLATE("Move here"), mvMessage);
	BMenuItem* cpItem = new BMenuItem(B_TRANSLATE("Copy here"), cpMessage);
	BMenuItem* chItem = new BMenuItem(B_TRANSLATE("Cancel"), NULL);

	// if the refs point to different directorys disable the cd menu item
	bool differentDirs = false;
	BDirectory firstDir;
	entry_ref ref;
	int i = 0;
	while (message->FindRef("refs", i++, &ref) == B_OK) {
		BNode node(&ref);
		BEntry entry(&ref);
		BDirectory dir;
		if (node.IsDirectory())
			dir.SetTo(&ref);
		else
			entry.GetParent(&dir);

		if (i == 1) {
			node_ref nodeRef;
			dir.GetNodeRef(&nodeRef);
			firstDir.SetTo(&nodeRef);
		} else if (firstDir != dir) {
			differentDirs = true;
			break;
		}
	}
	if (differentDirs)
		cdItem->SetEnabled(false);

	BPopUpMenu *menu = new BPopUpMenu(
		"Secondary mouse button drop menu");
	menu->SetAsyncAutoDestruct(true);
	menu->AddItem(insertItem);
	menu->AddSeparatorItem();
	menu->AddItem(cdItem);
	menu->AddItem(lnItem);
	menu->AddItem(mvItem);
	menu->AddItem(cpItem);
	menu->AddSeparatorItem();
	menu->AddItem(chItem);
	menu->SetTargetForItems(this);
	menu->Go(point, true, true, true);
}


void
TermView::_DoSecondaryMouseDropAction(BMessage* message)
{
	int8 action = -1;
	message->FindInt8("action", &action);

	BString outString = "";
	BString itemString = "";

	switch (action) {
		case kInsert:
			break;
		case kChangeDirectory:
			outString = "cd ";
			break;
		case kLinkFiles:
			outString = "ln -s ";
			break;
		case kMoveFiles:
			outString = "mv ";
			break;
		case kCopyFiles:
			outString = "cp ";
			break;

		default:
			return;
	}

	bool listContainsDirectory = false;
	entry_ref ref;
	int32 i = 0;
	while (message->FindRef("refs", i++, &ref) == B_OK) {
		BEntry ent(&ref);
		BNode node(&ref);
		BPath path(&ent);
		BString string(path.Path());

		if (node.IsDirectory())
			listContainsDirectory = true;

		if (i > 1)
			itemString += " ";

		if (action == kChangeDirectory) {
			if (!node.IsDirectory()) {
				int32 slash = string.FindLast("/");
				string.Truncate(slash);
			}
			string.CharacterEscape(kShellEscapeCharacters, '\\');
			itemString += string;
			break;
		}
		string.CharacterEscape(kShellEscapeCharacters, '\\');
		itemString += string;
	}

	if (listContainsDirectory && action == kCopyFiles)
		outString += "-R ";

	outString += itemString;

	if (action == kLinkFiles || action == kMoveFiles || action == kCopyFiles)
		outString += " .";

	if (action != kInsert)
		outString += "\n";

	_WritePTY(outString.String(), outString.Length());
}


//! Gets dropped file full path and display it at cursor position.
void
TermView::_DoFileDrop(entry_ref& ref)
{
	BEntry ent(&ref);
	BPath path(&ent);
	BString string(path.Path());

	string.CharacterEscape(kShellEscapeCharacters, '\\');
	_WritePTY(string.String(), string.Length());
}


/*!	Text buffer must already be locked.
*/
void
TermView::_SynchronizeWithTextBuffer(int32 visibleDirtyTop,
	int32 visibleDirtyBottom)
{
	TerminalBufferDirtyInfo& info = fTextBuffer->DirtyInfo();
	int32 linesScrolled = info.linesScrolled;

//debug_printf("TermView::_SynchronizeWithTextBuffer(): dirty: %ld - %ld, "
//"scrolled: %ld, visible dirty: %ld - %ld\n", info.dirtyTop, info.dirtyBottom,
//info.linesScrolled, visibleDirtyTop, visibleDirtyBottom);

	bigtime_t now = system_time();
	bigtime_t timeElapsed = now - fLastSyncTime;
	if (timeElapsed > 2 * kSyncUpdateGranularity) {
		// last sync was ages ago
		fLastSyncTime = now;
		fScrolledSinceLastSync = linesScrolled;
	}

	if (fSyncRunner == NULL) {
		// We consider clocked syncing when more than a full screen height has
		// been scrolled in less than a sync update period. Once we're
		// actively considering it, the same condition will convince us to
		// actually do it.
		if (fScrolledSinceLastSync + linesScrolled <= fRows) {
			// Condition doesn't hold yet. Reset if time is up, or otherwise
			// keep counting.
			if (timeElapsed > kSyncUpdateGranularity) {
				fConsiderClockedSync = false;
				fLastSyncTime = now;
				fScrolledSinceLastSync = linesScrolled;
			} else
				fScrolledSinceLastSync += linesScrolled;
		} else if (fConsiderClockedSync) {
			// We are convinced -- create the sync runner.
			fLastSyncTime = now;
			fScrolledSinceLastSync = 0;

			BMessage message(MSG_TERMINAL_BUFFER_CHANGED);
			fSyncRunner = new(std::nothrow) BMessageRunner(BMessenger(this),
				&message, kSyncUpdateGranularity);
			if (fSyncRunner != NULL && fSyncRunner->InitCheck() == B_OK)
				return;

			delete fSyncRunner;
			fSyncRunner = NULL;
		} else {
			// Looks interesting so far. Reset the counts and consider clocked
			// syncing.
			fConsiderClockedSync = true;
			fLastSyncTime = now;
			fScrolledSinceLastSync = 0;
		}
	} else if (timeElapsed < kSyncUpdateGranularity) {
		// sync time not passed yet -- keep counting
		fScrolledSinceLastSync += linesScrolled;
		return;
	}

	if (fScrolledSinceLastSync + linesScrolled <= fRows) {
		// time's up, but not enough happened
		delete fSyncRunner;
		fSyncRunner = NULL;
		fLastSyncTime = now;
		fScrolledSinceLastSync = linesScrolled;
	} else {
		// Things are still rolling, but the sync time's up.
		fLastSyncTime = now;
		fScrolledSinceLastSync = 0;
	}

	fVisibleTextBufferChanged = true;

	// Simple case first -- complete invalidation.
	if (info.invalidateAll) {
		Invalidate();
		_UpdateScrollBarRange();
		// The selection is tracked by libghostty: keep it across resize and
		// reflow; clear it when the active screen has none (e.g. alternate
		// screen).
		_SyncSelectionFromTerminal();

		fCursor = fTextBuffer->Cursor();
		_ActivateCursor(false);

		info.Reset();
		return;
	}

	BRect bounds = Bounds();
	int32 firstVisible = _LineAt(0);
	int32 lastVisible = _LineAt(bounds.bottom);
	int32 historySize = fTextBuffer->HistorySize();

	bool doScroll = false;
	if (linesScrolled > 0) {
		_UpdateScrollBarRange();

		visibleDirtyTop -= linesScrolled;
		visibleDirtyBottom -= linesScrolled;

		if (firstVisible < 0) {
			firstVisible -= linesScrolled;
			lastVisible -= linesScrolled;

			float scrollOffset;
			if (firstVisible < -historySize) {
				firstVisible = -historySize;
				doScroll = true;
				scrollOffset = -historySize * fFontHeight;
				// We need to invalidate the lower linesScrolled lines of the
				// visible text buffer, since those will be scrolled up and
				// need to be replaced. We just use visibleDirty{Top,Bottom}
				// for that purpose. Unless invoked from ScrollTo() (i.e.
				// user-initiated scrolling) those are unused. In the unlikely
				// case that the user is scrolling at the same time we may
				// invalidate too many lines, since we have to extend the given
				// region.
				// Note that in the firstVisible == 0 case the new lines are
				// already in the dirty region, so they will be updated anyway.
				if (visibleDirtyTop <= visibleDirtyBottom) {
					if (lastVisible < visibleDirtyTop)
						visibleDirtyTop = lastVisible;
					if (visibleDirtyBottom < lastVisible + linesScrolled)
						visibleDirtyBottom = lastVisible + linesScrolled;
				} else {
					visibleDirtyTop = lastVisible + 1;
					visibleDirtyBottom = lastVisible + linesScrolled;
				}
			} else
				scrollOffset = fScrollOffset - linesScrolled * fFontHeight;

			_ScrollTo(scrollOffset, false);
		} else
			doScroll = true;

		if (doScroll && lastVisible >= firstVisible
			&& !(info.IsDirtyRegionValid() && firstVisible >= info.dirtyTop
				&& lastVisible <= info.dirtyBottom)) {
			// scroll manually
			float scrollBy = linesScrolled * fFontHeight;
			BRect destRect(Frame().OffsetToCopy(B_ORIGIN));
			BRect sourceRect(destRect.OffsetByCopy(0, scrollBy));

			// invalidate the current cursor position before scrolling
			_InvalidateTextRect(fCursor.x, fCursor.y, fCursor.x, fCursor.y);

//debug_printf("CopyBits(((%f, %f) - (%f, %f)) -> (%f, %f) - (%f, %f))\n",
//sourceRect.left, sourceRect.top, sourceRect.right, sourceRect.bottom,
//destRect.left, destRect.top, destRect.right, destRect.bottom);
			CopyBits(sourceRect, destRect);
		}

		// move highlights (the selection is tracked by libghostty in
		// absolute screen coordinates and is synced below)
		for (int32 i = 0; Highlight* highlight = fHighlights.ItemAt(i); i++) {
			if (highlight == &fSelection || highlight->IsEmpty())
				continue;

			highlight->ScrollRange(linesScrolled);

			if (highlight->Start().y < -historySize)
				_ClearHighlight(highlight);
		}
	}

	// invalidate dirty region
	if (info.IsDirtyRegionValid()) {
		_InvalidateTextRect(0, info.dirtyTop, fTextBuffer->Width() - 1,
			info.dirtyBottom);
	}

	if (visibleDirtyTop <= visibleDirtyBottom)
		info.ExtendDirtyRegion(visibleDirtyTop, visibleDirtyBottom);

	// invalidate cursor, if it changed
	TermPos cursor = fTextBuffer->Cursor();
	if (fCursor != cursor || linesScrolled != 0) {
		// Before we scrolled we did already invalidate the old cursor.
		if (!doScroll)
			_InvalidateTextRect(fCursor.x, fCursor.y, fCursor.x, fCursor.y);
		fCursor = cursor;
		_InvalidateTextRect(fCursor.x, fCursor.y, fCursor.x, fCursor.y);
		_ActivateCursor(false);
	}

	// Keep the selection in sync with the terminal (it is tracked by
	// libghostty across scrolls, history drops, and reflow).
	_SyncSelectionFromTerminal();

	// Keep the scroll bar in sync with the terminal (total rows and viewport
	// position can change with new output).
	_UpdateScrollBarRange();

	info.Reset();
}


void
TermView::_VisibleTextBufferChanged()
{
	if (!fVisibleTextBufferChanged)
		return;

	fVisibleTextBufferChanged = false;
	fActiveState->VisibleTextBufferChanged();
}


/*!	Write strings to PTY device. If encoding system isn't UTF8, change
	encoding to UTF8 before writing PTY.
*/
void
TermView::_WritePTY(const char* text, int32 numBytes)
{
	if (fEncoding != M_UTF8) {
		while (numBytes > 0) {
			char buffer[1024];
			int32 bufferSize = sizeof(buffer);
			int32 sourceSize = numBytes;
			int32 state = 0;
			if (convert_to_utf8(fEncoding, text, &sourceSize, buffer,
					&bufferSize, &state) != B_OK || bufferSize == 0) {
				break;
			}

			fShell->Write(buffer, bufferSize);
			text += sourceSize;
			numBytes -= sourceSize;
		}
	} else {
		fShell->Write(text, numBytes);
	}
}


//! Returns the square of the actual pixel distance between both points
float
TermView::_MouseDistanceSinceLastClick(BPoint where)
{
	return (fLastClickPoint.x - where.x) * (fLastClickPoint.x - where.x)
		+ (fLastClickPoint.y - where.y) * (fLastClickPoint.y - where.y);
}


void
TermView::_SendMouseEvent(BPoint where, int32 buttons, int32 modifiers,
	bool motion, bool upEvent, int wheelButtons)
{
	if (fShell == NULL)
		return;

	GhosttyVT* ghostty = fShell->Ghostty();
	if (ghostty == NULL)
		return;

	// Work out the action and the button involved.
	GhosttyMouseAction action;
	GhosttyMouseButton button = GHOSTTY_MOUSE_BUTTON_UNKNOWN;

	if (wheelButtons != 0) {
		action = GHOSTTY_MOUSE_ACTION_PRESS;
		button = (wheelButtons & MOUSE_WHEEL_UP) != 0
			? GHOSTTY_MOUSE_BUTTON_FOUR : GHOSTTY_MOUSE_BUTTON_FIVE;
	} else if (motion) {
		action = GHOSTTY_MOUSE_ACTION_MOTION;
		button = _HaikuButtonsToGhosttyButton(buttons);
	} else if (upEvent) {
		action = GHOSTTY_MOUSE_ACTION_RELEASE;
		// The released button is one that was held before this event and
		// is no longer held. In SelectState::MouseUp `buttons` is 0, so
		// fall back to the previously held buttons.
		int32 released = fMouseButtons & ~buttons;
		if (released == 0)
			released = fMouseButtons;
		button = _HaikuButtonsToGhosttyButton(released);
	} else {
		action = GHOSTTY_MOUSE_ACTION_PRESS;
		// The pressed button is one that is now down and was not held
		// before this event.
		int32 pressed = buttons & ~fMouseButtons;
		if (pressed == 0)
			pressed = buttons;
		button = _HaikuButtonsToGhosttyButton(pressed);
	}

	// For motion, a button is only reported if one is currently held.
	// For press/release, the event's own button counts as pressed.
	bool anyButtonPressed = upEvent ? (buttons != 0)
		: (button != GHOSTTY_MOUSE_BUTTON_UNKNOWN);

	uint8_t encoded[64];
	size_t encodedLen = ghostty->EncodeMouse(action, button,
		_HaikuModsToGhosttyMods(modifiers), where.x, where.y,
		anyButtonPressed, encoded, sizeof(encoded));
	if (encodedLen > 0)
		fShell->Write(encoded, encodedLen);
}


void
TermView::MouseDown(BPoint where)
{
	if (!IsFocus())
		MakeFocus();

	_UpdateModifiers();

	BMessage* currentMessage = Window()->CurrentMessage();
	int32 buttons = currentMessage->GetInt32("buttons", 0);

	fActiveState->MouseDown(where, buttons, fModifiers);

	fMouseButtons = buttons;
	fLastClickPoint = where;
}


void
TermView::MouseMoved(BPoint where, uint32 transit, const BMessage *message)
{
	_UpdateModifiers();

	fActiveState->MouseMoved(where, transit, message, fModifiers);
}


void
TermView::MouseUp(BPoint where)
{
	_UpdateModifiers();

	int32 buttons = Window()->CurrentMessage()->GetInt32("buttons", 0);

	fActiveState->MouseUp(where, buttons);

	fMouseButtons = buttons;
}


//! Select a range of text.
void
TermView::_Select(TermPos start, TermPos end, bool inclusive,
	bool setInitialSelection)
{
	TextBufferSyncLocker _(this);

	_SynchronizeWithTextBuffer(0, -1);

	if (end < start)
		std::swap(start, end);

	if (inclusive)
		end.x++;

//debug_printf("TermView::_Select(): (%ld, %ld) - (%ld, %ld)\n", start.x,
//start.y, end.x, end.y);

	if (start.x < 0)
		start.x = 0;
	if (end.x > fColumns)
		end.x = fColumns;

	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	int32 totalRows = 0;
	if (ghostty != NULL) {
		GhosttyTerminalScrollbar bar;
		if (ghostty->GetScrollbar(bar))
			totalRows = (int32)bar.total;
	}

	TermPos minPos(0, 0);
	TermPos maxPos(0, totalRows);
	start = restrict_value(start, minPos, maxPos);
	end = restrict_value(end, minPos, maxPos);

	if (!fSelection.IsEmpty())
		_InvalidateScreenRange(fSelection.Start(), fSelection.End());

	fSelection.SetRange(start, end);

	if (setInitialSelection) {
		fInitialSelectionStart = fSelection.Start();
		fInitialSelectionEnd = fSelection.End();
	}

	if (ghostty != NULL) {
		ghostty->SetSelectionRange(start, end);
		// The render state carries the per-row selection ranges used for
		// drawing, so refresh it right away and redraw the selection.
		ghostty->Update(fTextBuffer);
		fTextBuffer->DirtyInfo().Reset();
	}

	_InvalidateScreenRange(fSelection.Start(), fSelection.End());
}


//! Extend selection (shift + mouse click).
void
TermView::_ExtendSelection(TermPos pos, bool inclusive,
	bool useInitialSelection)
{
	if (!useInitialSelection && !_HasSelection())
		return;

	TermPos start = fSelection.Start();
	TermPos end = fSelection.End();

	if (useInitialSelection) {
		start = fInitialSelectionStart;
		end = fInitialSelectionEnd;
	}

	if (inclusive) {
		if (pos >= start && pos >= end)
			pos.x++;
	}

	if (pos < start)
		_Select(pos, end, false, !useInitialSelection);
	else if (pos > end)
		_Select(start, pos, false, !useInitialSelection);
	else if (useInitialSelection)
		_Select(start, end, false, false);
}


// clear the selection.
void
TermView::_Deselect()
{
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty != NULL) {
		ghostty->ClearSelection();
		ghostty->Update(fTextBuffer);
		fTextBuffer->DirtyInfo().Reset();
	}

	if (!fSelection.IsEmpty()) {
		_InvalidateScreenRange(fSelection.Start(), fSelection.End());
		fSelection.SetRange(TermPos(0, 0), TermPos(0, 0));
		fInitialSelectionStart.SetTo(0, 0);
		fInitialSelectionEnd.SetTo(0, 0);
	}
}


bool
TermView::_HasSelection() const
{
	return !fSelection.IsEmpty();
}


void
TermView::_SelectWord(BPoint where, bool extend, bool useInitialSelection)
{
	BAutolock _(fTextBuffer);

	TermPos pos = _ConvertToScreen(where);
	TermPos start, end;
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL
		|| !ghostty->SelectWordAt(pos.x, pos.y, start, end))
		return;

	if (extend) {
		if (start
				< (useInitialSelection
					? fInitialSelectionStart : fSelection.Start())) {
			_ExtendSelection(start, false, useInitialSelection);
		} else if (end
				> (useInitialSelection
					? fInitialSelectionEnd : fSelection.End())) {
			_ExtendSelection(end, false, useInitialSelection);
		} else if (useInitialSelection)
			_Select(start, end, false, false);
	} else
		_Select(start, end, false, !useInitialSelection);
}


void
TermView::_SelectLine(BPoint where, bool extend, bool useInitialSelection)
{
	TermPos pos = _ConvertToScreen(where);
	TermPos start, end;
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL
		|| !ghostty->SelectLineAt(pos.x, pos.y, start, end))
		return;

	if (extend) {
		if (start
				< (useInitialSelection
					? fInitialSelectionStart : fSelection.Start())) {
			_ExtendSelection(start, false, useInitialSelection);
		} else if (end
				> (useInitialSelection
					? fInitialSelectionEnd : fSelection.End())) {
			_ExtendSelection(end, false, useInitialSelection);
		} else if (useInitialSelection)
			_Select(start, end, false, false);
	} else
		_Select(start, end, false, !useInitialSelection);
}


void
TermView::_AddHighlight(Highlight* highlight)
{
	fHighlights.AddItem(highlight);

	if (!highlight->IsEmpty())
		_InvalidateTextRange(highlight->Start(), highlight->End());
}


void
TermView::_RemoveHighlight(Highlight* highlight)
{
	if (!highlight->IsEmpty())
		_InvalidateTextRange(highlight->Start(), highlight->End());

	fHighlights.RemoveItem(highlight);
}


bool
TermView::_ClearHighlight(Highlight* highlight)
{
	if (highlight->IsEmpty())
		return false;

	_InvalidateTextRange(highlight->Start(), highlight->End());

	highlight->SetRange(TermPos(0, 0), TermPos(0, 0));
	return true;
}


TermView::Highlight*
TermView::_CheckHighlightRegion(const TermPos &pos) const
{
	// The selection is stored in absolute screen coordinates; the render
	// state gives the selected range per viewport row.
	int32 selStart, selEnd;
	if (fTextBuffer->GetRowSelection(pos.y, selStart, selEnd)
		&& pos.x >= selStart && pos.x <= selEnd) {
		return const_cast<Highlight*>(&fSelection);
	}

	for (int32 i = 0; Highlight* highlight = fHighlights.ItemAt(i); i++) {
		if (highlight == &fSelection || highlight->IsEmpty())
			continue;
		if (highlight->RangeContains(pos))
			return highlight;
	}

	return NULL;
}


TermView::Highlight*
TermView::_CheckHighlightRegion(int32 row, int32 firstColumn,
	int32& lastColumn) const
{
	// The selection is stored in absolute screen coordinates; the render
	// state gives the selected range per viewport row (inclusive columns).
	int32 selStart, selEnd;
	if (fTextBuffer->GetRowSelection(row, selStart, selEnd)) {
		if (firstColumn < selStart) {
			if (lastColumn >= selStart) {
				// region starts before the selection, but intersects with it
				lastColumn = selStart - 1;
				return NULL;
			}
		} else if (firstColumn <= selEnd) {
			// region starts in the selection
			if (lastColumn > selEnd)
				lastColumn = selEnd;
			return const_cast<Highlight*>(&fSelection);
		}
	}

	Highlight* nextHighlight = NULL;

	for (int32 i = 0; Highlight* highlight = fHighlights.ItemAt(i); i++) {
		if (highlight == &fSelection || highlight->IsEmpty())
			continue;

		if (row == highlight->Start().y && firstColumn < highlight->Start().x
				&& lastColumn >= highlight->Start().x) {
			// region starts before the highlight, but intersects with it
			if (nextHighlight == NULL
				|| highlight->Start().x < nextHighlight->Start().x) {
				nextHighlight = highlight;
			}
			continue;
		}

		if (row == highlight->End().y && firstColumn < highlight->End().x
				&& lastColumn >= highlight->End().x) {
			// region starts in the highlight, but exceeds the end
			lastColumn = highlight->End().x - 1;
			return highlight;
		}

		TermPos pos(firstColumn, row);
		if (highlight->RangeContains(pos))
			return highlight;
	}

	if (nextHighlight != NULL)
		lastColumn = nextHighlight->Start().x - 1;
	return NULL;
}


void
TermView::GetFrameSize(float *width, float *height) const
{
	if (width != NULL)
		*width = fColumns * fFontWidth;

	if (height != NULL)
		*height = fRows * fFontHeight;
}


// Find a string, and select it if found
bool
TermView::Find(const BString &str, bool forwardSearch, bool matchCase,
	bool matchWord)
{
	// libghostty's search is always ASCII case-insensitive and has no
	// whole-word matching, so the match case / match word settings are
	// ignored.
	(void)matchCase;
	(void)matchWord;

	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return false;

	TextBufferSyncLocker _(this);
	_SynchronizeWithTextBuffer(0, -1);

	if (!ghostty->SearchSetNeedle(str.String()))
		return false;
	if (!ghostty->SearchRun())
		return false;

	// libghostty's "next" moves toward older content; "search forward"
	// means toward newer content (down).
	bool found = forwardSearch ? ghostty->SearchSelectPrev()
		: ghostty->SearchSelectNext();
	if (!found)
		return false;

	GhosttySelection match;
	if (!ghostty->SearchSelectedMatch(match))
		return false;
	ghostty->SetSelection(match);

	// The search scrolls the viewport to the match if needed; refresh the
	// buffer from the render state and redraw.
	ghostty->Update(fTextBuffer);
	fTextBuffer->DirtyInfo().Reset();
	Invalidate();
	_UpdateScrollBarRange();
	fCursor = fTextBuffer->Cursor();
	_ActivateCursor(false);
	_SyncSelectionFromTerminal();
	fInitialSelectionStart = fSelection.Start();
	fInitialSelectionEnd = fSelection.End();

	return true;
}


//! Get the selected text and copy to str
void
TermView::GetSelection(BString &str) const
{
	str.SetTo("");
	BAutolock _(fTextBuffer);
	_GetSelectionText(str);
}


bool
TermView::_GetSelectionText(BString& text) const
{
	text.SetTo("");
	GhosttyVT* ghostty = fShell != NULL ? fShell->Ghostty() : NULL;
	if (ghostty == NULL)
		return false;
	return ghostty->SelectionText(fSelection.Start(), fSelection.End(),
		text);
}


bool
TermView::CheckShellGone() const
{
	if (!fShell)
		return false;

	// check, if the shell does still live
	pid_t pid = fShell->ProcessID();
	team_info info;
	return get_team_info(pid, &info) == B_BAD_TEAM_ID;
}


void
TermView::InitiateDrag()
{
	BAutolock _(fTextBuffer);

	BString copyStr("");
	_GetSelectionText(copyStr);

	BMessage message(B_MIME_DATA);
	message.AddData("text/plain", B_MIME_TYPE, copyStr.String(),
		copyStr.Length());

	BPoint start = _ConvertFromTerminal(_ViewportPos(fSelection.Start()));
	BPoint end = _ConvertFromTerminal(_ViewportPos(fSelection.End()));

	BRect rect;
	if (fSelection.Start().y == fSelection.End().y)
		rect.Set(start.x, start.y, end.x + fFontWidth, end.y + fFontHeight);
	else
		rect.Set(0, start.y, fColumns * fFontWidth, end.y + fFontHeight);

	rect = rect & Bounds();

	DragMessage(&message, rect);
}


void
TermView::_ScrollTo(float y, bool scrollGfx)
{
	// Scrolling is handled by ScrollTo(), either via the scroll bar or
	// directly. The scrollGfx flag is kept for the existing callers.
	(void)scrollGfx;

	if (fScrollBar != NULL)
		fScrollBar->SetValue(y);
	else
		ScrollTo(BPoint(0, y));
}


void
TermView::DisableResizeView(int32 disableCount)
{
	fResizeViewDisableCount += disableCount;
}


void
TermView::_DrawInlineMethodString()
{
	if (!fInline || !fInline->String())
		return;

	const int32 numChars = BString(fInline->String()).CountChars();

	BPoint startPoint = _ConvertFromTerminal(fCursor);
	BPoint endPoint = startPoint;
	endPoint.x += fFontWidth * numChars;
	endPoint.y += fFontHeight + 1;

	BRect eraseRect(startPoint, endPoint);

	PushState();
	SetHighColor(fTextForeColor);
	FillRect(eraseRect);
	PopState();

	BPoint loc = _ConvertFromTerminal(fCursor);
	loc.y += fFontHeight;
	SetFont(&fHalfFont);
	SetHighColor(fTextBackColor);
	SetLowColor(fTextForeColor);
	DrawString(fInline->String(), loc);
}


void
TermView::_HandleInputMethodChanged(BMessage *message)
{
	const char *string = NULL;
	if (message->FindString("be:string", &string) < B_OK || string == NULL)
		return;

	_ActivateCursor(false);

	if (IsFocus())
		be_app->ObscureCursor();

	// If we find the "be:confirmed" boolean (and the boolean is true),
	// it means it's over for now, so the current InlineInput object
	// should become inactive. We will probably receive a
	// B_INPUT_METHOD_STOPPED message after this one.
	bool confirmed;
	if (message->FindBool("be:confirmed", &confirmed) != B_OK)
		confirmed = false;

	fInline->SetString("");

	Invalidate();
	// TODO: Debug only
	snooze(100000);

	fInline->SetString(string);
	fInline->ResetClauses();

	if (!confirmed && !fInline->IsActive())
		fInline->SetActive(true);

	// Get the clauses, and pass them to the InlineInput object
	// TODO: Find out if what we did it's ok, currently we don't consider
	// clauses at all, while the bebook says we should; though the visual
	// effect we obtained seems correct. Weird.
	int32 clauseCount = 0;
	int32 clauseStart;
	int32 clauseEnd;
	while (message->FindInt32("be:clause_start", clauseCount, &clauseStart)
			== B_OK
		&& message->FindInt32("be:clause_end", clauseCount, &clauseEnd)
			== B_OK) {
		if (!fInline->AddClause(clauseStart, clauseEnd))
			break;
		clauseCount++;
	}

	if (confirmed) {
		fInline->SetString("");
		_ActivateCursor(true);

		// now we need to feed ourselves the individual characters as if the
		// user would have pressed them now - this lets KeyDown() pick out all
		// the special characters like B_BACKSPACE, cursor keys and the like:
		const char* currPos = string;
		const char* prevPos = currPos;
		while (*currPos != '\0') {
			if ((*currPos & 0xC0) == 0xC0) {
				// found the start of an UTF-8 char, we collect while it lasts
				++currPos;
				while ((*currPos & 0xC0) == 0x80)
					++currPos;
			} else if ((*currPos & 0xC0) == 0x80) {
				// illegal: character starts with utf-8 intermediate byte, skip it
				prevPos = ++currPos;
			} else {
				// single byte character/code, just feed that
				++currPos;
			}
			KeyDown(prevPos, currPos - prevPos);
			prevPos = currPos;
		}
	} else {
		// temporarily show transient state of inline input
		int32 selectionStart = 0;
		int32 selectionEnd = 0;
		message->FindInt32("be:selection", 0, &selectionStart);
		message->FindInt32("be:selection", 1, &selectionEnd);

		fInline->SetSelectionOffset(selectionStart);
		fInline->SetSelectionLength(selectionEnd - selectionStart);
	}
	Invalidate();
}


void
TermView::_HandleInputMethodLocationRequest()
{
	BMessage message(B_INPUT_METHOD_EVENT);
	message.AddInt32("be:opcode", B_INPUT_METHOD_LOCATION_REQUEST);

	BString string(fInline->String());

	const int32 &limit = string.CountChars();
	BPoint where = _ConvertFromTerminal(fCursor);
	where.y += fFontHeight;

	for (int32 i = 0; i < limit; i++) {
		// Add the location of the UTF8 characters

		where.x += fFontWidth;
		ConvertToScreen(&where);

		message.AddPoint("be:location_reply", where);
		message.AddFloat("be:height_reply", fFontHeight);
	}

	fInline->Method()->SendMessage(&message);
}


void
TermView::_CancelInputMethod()
{
	if (!fInline)
		return;

	InlineInput *inlineInput = fInline;
	fInline = NULL;

	if (inlineInput->IsActive() && Window()) {
		Invalidate();

		BMessage message(B_INPUT_METHOD_EVENT);
		message.AddInt32("be:opcode", B_INPUT_METHOD_STOPPED);
		inlineInput->Method()->SendMessage(&message);
	}

	delete inlineInput;
}


void
TermView::_UpdateModifiers()
{
	// TODO: This method is a general work-around for missing or out-of-order
	// B_MODIFIERS_CHANGED messages. This should really be fixed where it is
	// broken (app server?).
	int32 oldModifiers = fModifiers;
	fModifiers = modifiers();
	if (fModifiers != oldModifiers && fActiveState != NULL)
		fActiveState->ModifiersChanged(oldModifiers, fModifiers);
}


void
TermView::_NextState(State* state)
{
	if (state != fActiveState) {
		if (fActiveState != NULL)
			fActiveState->Exited();
		fActiveState = state;
		fActiveState->Entered();
	}
}


// #pragma mark - Listener


TermView::Listener::~Listener()
{
}


void
TermView::Listener::NotifyTermViewQuit(TermView* view, int32 reason)
{
}


void
TermView::Listener::SetTermViewTitle(TermView* view, const char* title)
{
}


void
TermView::Listener::PreviousTermView(TermView* view)
{
}


void
TermView::Listener::NextTermView(TermView* view)
{
}


// #pragma mark -


#ifdef USE_DEBUG_SNAPSHOTS

void
TermView::MakeDebugSnapshots()
{
	BAutolock _(fTextBuffer);
	time_t timeStamp = time(NULL);
	fTextBuffer->MakeLinesSnapshots(timeStamp, ".TextBuffer.dump");
}


void
TermView::StartStopDebugCapture()
{
	BAutolock _(fTextBuffer);
	fTextBuffer->StartStopDebugCapture();
}

#endif
