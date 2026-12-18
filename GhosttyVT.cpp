/*
 * Copyright 2026, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * GhostTerminal - libghostty-vt wrapper.
 */


#include "GhosttyVT.h"

#include <algorithm>
#include <limits.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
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
	fRenderState(NULL),
	fRowIterator(NULL),
	fRowCells(NULL),
	fImageIterator(NULL),
	fKeyEncoder(NULL),
	fKeyEvent(NULL),
	fMouseEncoder(NULL),
	fMouseEvent(NULL),
	fSearch(NULL),
	fGesture(NULL),
	fGesturePress(NULL),
	fGestureDrag(NULL),
	fGestureRelease(NULL),
	fGestureAutoscrollTick(NULL),
	fCellWidthPx(0),
	fCellHeightPx(0),
	fLocker("GhosttyVT"),
	fShell(NULL),
	fBuffer(NULL),
	fLastPlacementsGeneration(0),
	fCursorStyle(BLOCK_CURSOR)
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

	result = ghostty_render_state_new(NULL, &fRenderState);
	if (result != GHOSTTY_SUCCESS || fRenderState == NULL) {
		fRenderState = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_render_state_row_iterator_new(NULL, &fRowIterator);
	if (result != GHOSTTY_SUCCESS || fRowIterator == NULL) {
		fRowIterator = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_render_state_row_cells_new(NULL, &fRowCells);
	if (result != GHOSTTY_SUCCESS || fRowCells == NULL) {
		fRowCells = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_render_state_image_iterator_new(NULL, &fImageIterator);
	if (result != GHOSTTY_SUCCESS || fImageIterator == NULL) {
		fImageIterator = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_key_encoder_new(NULL, &fKeyEncoder);
	if (result != GHOSTTY_SUCCESS || fKeyEncoder == NULL) {
		fKeyEncoder = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_key_event_new(NULL, &fKeyEvent);
	if (result != GHOSTTY_SUCCESS || fKeyEvent == NULL) {
		fKeyEvent = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_mouse_encoder_new(NULL, &fMouseEncoder);
	if (result != GHOSTTY_SUCCESS || fMouseEncoder == NULL) {
		fMouseEncoder = NULL;
		Free();
		return B_NO_MEMORY;
	}

	bool trackLastCell = true;
	ghostty_mouse_encoder_set(fMouseEncoder,
		GHOSTTY_MOUSE_ENCODER_OPT_TRACK_LAST_CELL, &trackLastCell);

	result = ghostty_mouse_event_new(NULL, &fMouseEvent);
	if (result != GHOSTTY_SUCCESS || fMouseEvent == NULL) {
		fMouseEvent = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_search_new(NULL, &fSearch, fTerminal);
	if (result != GHOSTTY_SUCCESS || fSearch == NULL) {
		fSearch = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_selection_gesture_new(NULL, &fGesture);
	if (result != GHOSTTY_SUCCESS || fGesture == NULL) {
		fGesture = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_selection_gesture_event_new(NULL, &fGesturePress,
		GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_PRESS);
	if (result != GHOSTTY_SUCCESS || fGesturePress == NULL) {
		fGesturePress = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_selection_gesture_event_new(NULL, &fGestureDrag,
		GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_DRAG);
	if (result != GHOSTTY_SUCCESS || fGestureDrag == NULL) {
		fGestureDrag = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_selection_gesture_event_new(NULL, &fGestureRelease,
		GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_RELEASE);
	if (result != GHOSTTY_SUCCESS || fGestureRelease == NULL) {
		fGestureRelease = NULL;
		Free();
		return B_NO_MEMORY;
	}

	result = ghostty_selection_gesture_event_new(NULL,
		&fGestureAutoscrollTick,
		GHOSTTY_SELECTION_GESTURE_EVENT_TYPE_AUTOSCROLL_TICK);
	if (result != GHOSTTY_SUCCESS || fGestureAutoscrollTick == NULL) {
		fGestureAutoscrollTick = NULL;
		Free();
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
	if (fGestureAutoscrollTick != NULL) {
		ghostty_selection_gesture_event_free(fGestureAutoscrollTick);
		fGestureAutoscrollTick = NULL;
	}
	if (fGestureRelease != NULL) {
		ghostty_selection_gesture_event_free(fGestureRelease);
		fGestureRelease = NULL;
	}
	if (fGestureDrag != NULL) {
		ghostty_selection_gesture_event_free(fGestureDrag);
		fGestureDrag = NULL;
	}
	if (fGesturePress != NULL) {
		ghostty_selection_gesture_event_free(fGesturePress);
		fGesturePress = NULL;
	}
	if (fGesture != NULL) {
		ghostty_selection_gesture_free(fGesture, fTerminal);
		fGesture = NULL;
	}
	if (fSearch != NULL) {
		ghostty_search_free(fSearch);
		fSearch = NULL;
	}
	if (fMouseEvent != NULL) {
		ghostty_mouse_event_free(fMouseEvent);
		fMouseEvent = NULL;
	}
	if (fMouseEncoder != NULL) {
		ghostty_mouse_encoder_free(fMouseEncoder);
		fMouseEncoder = NULL;
	}
	if (fKeyEvent != NULL) {
		ghostty_key_event_free(fKeyEvent);
		fKeyEvent = NULL;
	}
	if (fKeyEncoder != NULL) {
		ghostty_key_encoder_free(fKeyEncoder);
		fKeyEncoder = NULL;
	}
	if (fImageIterator != NULL) {
		ghostty_render_state_image_iterator_free(fImageIterator);
		fImageIterator = NULL;
	}
	if (fRowCells != NULL) {
		ghostty_render_state_row_cells_free(fRowCells);
		fRowCells = NULL;
	}
	if (fRowIterator != NULL) {
		ghostty_render_state_row_iterator_free(fRowIterator);
		fRowIterator = NULL;
	}
	if (fRenderState != NULL) {
		ghostty_render_state_free(fRenderState);
		fRenderState = NULL;
	}
	if (fTerminal != NULL) {
		ghostty_terminal_free(fTerminal);
		fTerminal = NULL;
	}

	fLastPlacementsGeneration = 0;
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
GhosttyVT::Resize(int columns, int rows, int cellWidthPx, int cellHeightPx)
{
	if (fTerminal == NULL)
		return B_NO_INIT;

	fCellWidthPx = cellWidthPx > 0 ? (uint32)cellWidthPx : 0;
	fCellHeightPx = cellHeightPx > 0 ? (uint32)cellHeightPx : 0;

	Lock();
	GhosttyResult result = ghostty_terminal_resize(fTerminal,
		(uint16_t)columns, (uint16_t)rows,
		(uint32_t)(cellWidthPx > 0 ? cellWidthPx : 0),
		(uint32_t)(cellHeightPx > 0 ? cellHeightPx : 0));
	Unlock();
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


bool
GhosttyVT::GetMode(GhosttyMode mode) const
{
	if (fTerminal == NULL)
		return false;

	fLocker.Lock();
	GhosttyTerminalModeConfig config;
	config.mode = mode;
	config.value = false;
	bool result = ghostty_terminal_get(fTerminal, GHOSTTY_TERMINAL_DATA_MODE,
		&config) == GHOSTTY_SUCCESS && config.value;
	fLocker.Unlock();

	return result;
}


bool
GhosttyVT::IsMouseTracking() const
{
	if (fTerminal == NULL)
		return false;

	fLocker.Lock();
	bool tracking = false;
	bool result = ghostty_terminal_get(fTerminal,
		GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking) == GHOSTTY_SUCCESS
		&& tracking;
	fLocker.Unlock();

	return result;
}


bool
GhosttyVT::IsMouseMotionTracking() const
{
	return GetMode(GHOSTTY_MODE_MOUSE_EVENT_BUTTON)
		|| GetMode(GHOSTTY_MODE_MOUSE_EVENT_ANY);
}


bool
GhosttyVT::KittyKeyboardEnabled() const
{
	if (fTerminal == NULL)
		return false;

	fLocker.Lock();
	GhosttyKittyKeyFlags flags = GHOSTTY_KITTY_KEY_DISABLED;
	bool result = ghostty_terminal_get(fTerminal,
		GHOSTTY_TERMINAL_DATA_KITTY_KEYBOARD_FLAGS, &flags)
			== GHOSTTY_SUCCESS && flags != GHOSTTY_KITTY_KEY_DISABLED;
	fLocker.Unlock();

	return result;
}


int32
GhosttyVT::ReadImagePlacements(TerminalImagePlacement* out, int32 max) const
{
	if (out == NULL || max <= 0 || fRenderState == NULL
		|| fImageIterator == NULL) {
		return 0;
	}

	if (ghostty_render_state_get(fRenderState,
			GHOSTTY_RENDER_STATE_DATA_IMAGE_ITERATOR, &fImageIterator)
			!= GHOSTTY_SUCCESS) {
		return 0;
	}

	int32 count = 0;
	while (count < max && ghostty_render_state_image_iterator_next(
			fImageIterator)) {
		TerminalImagePlacement& p = out[count];

		uint32_t imageID = 0;
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_ID, &imageID);
		uint64_t generation = 0;
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_GENERATION, &generation);

		GhosttyImageLayer layer = GHOSTTY_IMAGE_LAYER_ABOVE_TEXT;
		int32_t z = 0, vcol = 0, vrow = 0;
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_LAYER, &layer);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_Z, &z);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_COL, &vcol);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_ROW, &vrow);

		uint32_t gcols = 0, grows = 0, offx = 0, offy = 0;
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_GRID_COLS, &gcols);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_GRID_ROWS, &grows);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_X, &offx);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_Y, &offy);

		uint32_t pwidth = 0, pheight = 0, sx = 0, sy = 0, sw = 0, sh = 0;
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_WIDTH, &pwidth);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_HEIGHT, &pheight);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_X, &sx);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_Y, &sy);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_WIDTH, &sw);
		ghostty_render_state_image_get(fImageIterator,
			GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_HEIGHT, &sh);

		p.imageID = (int32)imageID;
		p.generation = generation;
		p.layer = (int32)layer;
		p.z = (int32)z;
		p.viewportCol = (int32)vcol;
		p.viewportRow = (int32)vrow;
		p.gridCols = (int32)gcols;
		p.gridRows = (int32)grows;
		p.cellOffsetX = (int32)offx;
		p.cellOffsetY = (int32)offy;
		p.pixelWidth = (int32)pwidth;
		p.pixelHeight = (int32)pheight;
		p.sourceX = (int32)sx;
		p.sourceY = (int32)sy;
		p.sourceWidth = (int32)sw;
		p.sourceHeight = (int32)sh;
		count++;
	}

	return count;
}


bool
GhosttyVT::ReadImagePixels(uint32_t imageID, const uint8_t** pixels,
	int32& width, int32& height, int32& format, uint64* generation) const
{
	if (pixels == NULL || fTerminal == NULL)
		return false;

	fLocker.Lock();
	GhosttyKittyGraphics graphics = NULL;
	bool ok = ghostty_terminal_get(fTerminal,
		GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &graphics) == GHOSTTY_SUCCESS
		&& graphics != NULL;
	GhosttyKittyGraphicsImage image = ok
		? ghostty_kitty_graphics_image(graphics, imageID) : NULL;
	if (image != NULL) {
		uint32_t w = 0, h = 0;
		int32_t fmt = 0;
		uint64_t gen = 0;
		GhosttyString data = { NULL, 0 };
		if (ghostty_kitty_graphics_image_get(image,
				GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_WIDTH, &w) == GHOSTTY_SUCCESS
			&& ghostty_kitty_graphics_image_get(image,
				GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_HEIGHT, &h) == GHOSTTY_SUCCESS
			&& ghostty_kitty_graphics_image_get(image,
				GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_FORMAT, &fmt) == GHOSTTY_SUCCESS
			&& ghostty_kitty_graphics_image_get(image,
				GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_PIXELS, &data) == GHOSTTY_SUCCESS
			&& data.ptr != NULL) {
			width = (int32)w;
			height = (int32)h;
			format = (int32)fmt;
			*pixels = (const uint8_t*)data.ptr;
			if (generation != NULL) {
				ghostty_kitty_graphics_image_get(image,
					GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_GENERATION, &gen);
				*generation = gen;
			}
		} else {
			ok = false;
		}
	} else {
		ok = false;
	}
	fLocker.Unlock();
	return ok;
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


// Render bridge

void
GhosttyVT::Update(TerminalBuffer* buffer)
{
	if (fTerminal == NULL || fRenderState == NULL || fRowIterator == NULL
		|| fRowCells == NULL || buffer == NULL) {
		return;
	}

	// begin_update needs terminal access; end_update only touches the render
	// state, so the lock is held for the begin phase only.
	Lock();
	ghostty_render_state_begin_update(fRenderState, fTerminal);
	Unlock();
	ghostty_render_state_end_update(fRenderState);

	GhosttyRenderStateDirty dirty = GHOSTTY_RENDER_STATE_DIRTY_FALSE;
	if (ghostty_render_state_get(fRenderState,
			GHOSTTY_RENDER_STATE_DATA_DIRTY, &dirty) != GHOSTTY_SUCCESS) {
		return;
	}

	// Image placement changes may not mark text rows dirty, so watch the
	// placement generation and force a full redraw when it changes.
	uint64_t placementsGeneration = 0;
	if (ghostty_render_state_get(fRenderState,
			GHOSTTY_RENDER_STATE_DATA_IMAGE_PLACEMENTS_GENERATION,
			&placementsGeneration) == GHOSTTY_SUCCESS
		&& placementsGeneration != fLastPlacementsGeneration) {
		fLastPlacementsGeneration = placementsGeneration;
		dirty = GHOSTTY_RENDER_STATE_DIRTY_FULL;
	}

	if (dirty == GHOSTTY_RENDER_STATE_DIRTY_FALSE) {
		// The cursor can move (e.g. arrow keys) without any row becoming
		// dirty. Read it anyway and invalidate the affected rows.
		TermPos cursor = _ReadCursorPos();

		TermPos oldCursor = buffer->Cursor();
		if (oldCursor != cursor) {
			buffer->BridgeSetCursor(cursor.x, cursor.y);
			if (oldCursor.y >= 0 || cursor.y >= 0) {
				int32 top = oldCursor.y < 0 ? cursor.y
					: (cursor.y < 0 ? oldCursor.y
						: std::min(oldCursor.y, cursor.y));
				int32 bottom = oldCursor.y < 0 ? cursor.y
					: (cursor.y < 0 ? oldCursor.y
						: std::max(oldCursor.y, cursor.y));
				buffer->BridgeMarkDirty(top, bottom, false);
			}
		}
		ghostty_render_state_clean(fRenderState);
		return;
	}

	uint16_t cols = 0;
	uint16_t rows = 0;
	ghostty_render_state_get(fRenderState, GHOSTTY_RENDER_STATE_DATA_COLS,
		&cols);
	ghostty_render_state_get(fRenderState, GHOSTTY_RENDER_STATE_DATA_ROWS,
		&rows);

	buffer->BridgeSetAlternateScreen(IsAlternateScreenActive());

	// Populate the row iterator for this frame.
	ghostty_render_state_get(fRenderState,
		GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &fRowIterator);

	TerminalCell* cells = new(std::nothrow) TerminalCell[cols];
	if (cells == NULL)
		return;

	int32 dirtyTop = INT32_MAX;
	int32 dirtyBottom = -1;

	while (ghostty_render_state_row_iterator_next(fRowIterator)) {
		int32 viewportY = -1;
		ghostty_render_state_row_get(fRowIterator,
			GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &viewportY);
		if (viewportY < 0 || viewportY >= rows)
			continue;

		ghostty_render_state_row_get(fRowIterator,
			GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &fRowCells);

		int32 length = 0;
		for (uint16_t x = 0; x < cols; x++) {
			if (ghostty_render_state_row_cells_select(fRowCells, x)
					!= GHOSTTY_SUCCESS) {
				break;
			}

			GhosttyStyle style;
			ghostty_render_state_row_cells_get(fRowCells,
				GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);

			uint8_t utf8[16];
			GhosttyBuffer graphemes = { utf8, sizeof(utf8), 0 };
			GhosttyResult result = ghostty_render_state_row_cells_get(
				fRowCells,
				GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8,
				&graphemes);

			GhosttyCell rawCell = 0;
			ghostty_render_state_row_cells_get(fRowCells,
				GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &rawCell);
			GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
			ghostty_cell_get(rawCell, GHOSTTY_CELL_DATA_WIDE, &wide);

			TerminalCell& cell = cells[x];
			cell.character = kNonCharacter;
			cell.attributes = Attributes();
			_ConvertStyle(style, cell.attributes);

			if (result == GHOSTTY_SUCCESS && graphemes.len > 0) {
				cell.character = UTF8Char((const char*)utf8,
					graphemes.len > 4 ? 4 : (int32)graphemes.len);
			}

			if (wide == GHOSTTY_CELL_WIDE_WIDE) {
				cell.attributes.state |= A_WIDTH;
			}

			length = x + 1;
		}

		buffer->BridgeSetLine(viewportY, cells, length, false);

		// Row-local selection range (inclusive columns) for drawing.
		GhosttyRenderStateRowSelection rowSelection = GHOSTTY_INIT_SIZED(
			GhosttyRenderStateRowSelection);
		if (ghostty_render_state_row_get(fRowIterator,
				GHOSTTY_RENDER_STATE_ROW_DATA_SELECTION,
				&rowSelection) == GHOSTTY_SUCCESS) {
			buffer->BridgeSetRowSelection(viewportY, rowSelection.start_x,
				rowSelection.end_x);
		} else {
			buffer->BridgeClearRowSelection(viewportY);
		}

		if (viewportY < dirtyTop)
			dirtyTop = viewportY;
		if (viewportY > dirtyBottom)
			dirtyBottom = viewportY;
	}

	delete[] cells;

	// Cursor
	GhosttyRenderStateCursor cursor = GHOSTTY_INIT_SIZED(
		GhosttyRenderStateCursor);
	if (ghostty_render_state_get(fRenderState,
			GHOSTTY_RENDER_STATE_DATA_CURSOR, &cursor) != GHOSTTY_SUCCESS) {
		cursor.visual_style = GHOSTTY_CURSOR_STYLE_BLOCK;
		cursor.viewport_has_value = false;
	}
	TermPos cursorPos = cursor.viewport_has_value
		? TermPos((int32)cursor.viewport_x, (int32)cursor.viewport_y)
		: TermPos(-1, -1);

	switch (cursor.visual_style) {
		case GHOSTTY_CURSOR_STYLE_UNDERLINE:
			fCursorStyle = UNDERLINE_CURSOR;
			break;
		case GHOSTTY_CURSOR_STYLE_BAR:
			fCursorStyle = IBEAM_CURSOR;
			break;
		case GHOSTTY_CURSOR_STYLE_BLOCK:
		case GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW:
		default:
			fCursorStyle = BLOCK_CURSOR;
			break;
	}
	TermPos oldCursor = buffer->Cursor();
	buffer->BridgeSetCursor(cursorPos.x, cursorPos.y);

	// Collect image placements for this frame. The render state is clean
	// only after we read them, so do it before ghostty_render_state_clean.
	const int32 kMaxPlacements = 64;
	TerminalImagePlacement placements[kMaxPlacements];
	int32 placementCount = 0;
	if (fImageIterator != NULL) {
		placementCount = ReadImagePlacements(placements, kMaxPlacements);
	}
	buffer->BridgeSetImages(placements, placementCount);

	// The cursor may have moved to a row that wasn't dirty; include the old
	// and new cursor rows so it is redrawn there. A hidden cursor (-1) has
	// no row to redraw.
	if (oldCursor.y >= 0) {
		if (oldCursor.y < dirtyTop)
			dirtyTop = oldCursor.y;
		if (oldCursor.y > dirtyBottom)
			dirtyBottom = oldCursor.y;
	}
	if (cursorPos.y >= 0) {
		if (cursorPos.y < dirtyTop)
			dirtyTop = cursorPos.y;
		if (cursorPos.y > dirtyBottom)
			dirtyBottom = cursorPos.y;
	}

	// Mark dirty lines for TermView to redraw.
	if (dirty == GHOSTTY_RENDER_STATE_DIRTY_FULL) {
		buffer->BridgeMarkDirty(0, rows - 1, true);
	} else if (dirtyTop <= dirtyBottom) {
		buffer->BridgeMarkDirty(dirtyTop, dirtyBottom, false);
	}

	ghostty_render_state_clean(fRenderState);
}


void
GhosttyVT::_ConvertStyle(const GhosttyStyle& style,
	Attributes& attributes) const
{
	if (style.flags & GHOSTTY_STYLE_FLAG_BOLD)
		attributes.state |= BOLD;
	if (style.flags & GHOSTTY_STYLE_FLAG_INVERSE)
		attributes.state |= INVERSE;
	if (style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE)
		attributes.state |= HIDDEN;
	if (style.flags & GHOSTTY_STYLE_FLAG_OVERLINE)
		attributes.state |= OVERLINE;

	int underline = GHOSTTY_STYLE_UNDERLINE(style);
	if (underline != GHOSTTY_SGR_UNDERLINE_NONE) {
		switch (underline) {
			case GHOSTTY_SGR_UNDERLINE_SINGLE:
				attributes.SetUnder(SINGLE_UNDERLINE);
				break;
			case GHOSTTY_SGR_UNDERLINE_DOUBLE:
				attributes.SetUnder(DOUBLE_UNDERLINE);
				break;
			case GHOSTTY_SGR_UNDERLINE_CURLY:
				attributes.SetUnder(CURLY_UNDERLINE);
				break;
			case GHOSTTY_SGR_UNDERLINE_DOTTED:
				attributes.SetUnder(DOTTED_UNDERLINE);
				break;
			case GHOSTTY_SGR_UNDERLINE_DASHED:
				attributes.SetUnder(DASHED_UNDERLINE);
				break;
			default:
				attributes.SetUnder(SINGLE_UNDERLINE);
				break;
		}
	}

	switch (style.fg_color.tag) {
		case GHOSTTY_STYLE_COLOR_RGB:
			attributes.SetDirectForeground(style.fg_color.value.rgb.r,
				style.fg_color.value.rgb.g, style.fg_color.value.rgb.b);
			break;
		case GHOSTTY_STYLE_COLOR_PALETTE:
			attributes.SetIndexedForeground(style.fg_color.value.palette);
			break;
		default:
			break;
	}

	switch (style.bg_color.tag) {
		case GHOSTTY_STYLE_COLOR_RGB:
			attributes.SetDirectBackground(style.bg_color.value.rgb.r,
				style.bg_color.value.rgb.g, style.bg_color.value.rgb.b);
			break;
		case GHOSTTY_STYLE_COLOR_PALETTE:
			attributes.SetIndexedBackground(style.bg_color.value.palette);
			break;
		default:
			break;
	}

	switch (style.underline_color.tag) {
		case GHOSTTY_STYLE_COLOR_RGB:
			attributes.SetDirectUnderline(style.underline_color.value.rgb.r,
				style.underline_color.value.rgb.g,
				style.underline_color.value.rgb.b);
			break;
		case GHOSTTY_STYLE_COLOR_PALETTE:
			attributes.SetIndexedUnderline(
				style.underline_color.value.palette);
			break;
		default:
			break;
	}
}


// OSC 8 hyperlinks

bool
GhosttyVT::HyperlinkSpan(int32 row, int32 column, BString& uri, int32& startX,
	int32& endX)
{
	uri.Truncate(0);
	startX = column;
	endX = column + 1;

	if (fTerminal == NULL || column < 0)
		return false;

	Lock();
	int32 columns = Columns();
	if (row < 0 || !_ReadHyperlinkUri(row, column, uri)) {
		Unlock();
		return false;
	}

	// Scan left for the first cell with the same URI.
	int32 left = column;
	while (left > 0) {
		BString candidate;
		if (!_ReadHyperlinkUri(row, left - 1, candidate)
			|| candidate != uri) {
			break;
		}
		left--;
	}

	// Scan right for the last cell with the same URI.
	int32 right = column;
	while (right + 1 < columns) {
		BString candidate;
		if (!_ReadHyperlinkUri(row, right + 1, candidate)
			|| candidate != uri) {
			break;
		}
		right++;
	}
	Unlock();

	startX = left;
	endX = right + 1;
	return true;
}


bool
GhosttyVT::_ReadHyperlinkUri(int32 screenY, int32 column, BString& uri)
{
	uri.Truncate(0);
	if (fTerminal == NULL || screenY < 0 || column < 0)
		return false;

	GhosttyPoint point;
	point.tag = GHOSTTY_POINT_TAG_SCREEN;
	point.value.coordinate.x = (uint16_t)column;
	point.value.coordinate.y = (uint32_t)screenY;

	GhosttyGridRef ref = { NULL, 0, 0 };
	if (ghostty_terminal_grid_ref(fTerminal, point, &ref) != GHOSTTY_SUCCESS)
		return false;

	// Query the required length first (NULL/0 returns GHOSTTY_OUT_OF_SPACE
	// with the needed size, or GHOSTTY_SUCCESS with length 0 when the cell
	// has no hyperlink).
	size_t length = 0;
	GhosttyResult result = ghostty_grid_ref_hyperlink_uri(&ref, NULL, 0,
		&length);
	if (result != GHOSTTY_OUT_OF_SPACE || length == 0)
		return false;

	uint8_t* buffer = (uint8_t*)malloc(length);
	if (buffer == NULL)
		return false;

	result = ghostty_grid_ref_hyperlink_uri(&ref, buffer, length, &length);
	if (result == GHOSTTY_SUCCESS && length > 0)
		uri.SetTo((const char*)buffer, (int32)length);

	free(buffer);
	return result == GHOSTTY_SUCCESS && length > 0;
}


// Key encoding

size_t
GhosttyVT::EncodeKey(GhosttyKey key, GhosttyMods mods,
	GhosttyMods consumedMods, GhosttyKeyAction action, const char* utf8,
	size_t utf8Len, uint32_t unshiftedCodepoint, uint8_t* buffer,
	size_t bufferLen)
{
	if (fTerminal == NULL || fKeyEncoder == NULL || fKeyEvent == NULL)
		return 0;

	// Sync the encoder with the terminal's current modes and Kitty flags.
	Lock();
	ghostty_key_encoder_set_from_terminal(fKeyEncoder, fTerminal);
	Unlock();

	// Keep the old GhostTerminal behavior for Alt: plain Alt does not get an
	// ESC prefix (the Option-as-Meta preference is handled separately in
	// TermView). Mode 1036 (alt_esc_prefix) defaults to on in the terminal,
	// so override it here.
	bool altEscPrefix = false;
	ghostty_key_encoder_set(fKeyEncoder,
		GHOSTTY_KEY_ENCODER_OPT_ALT_ESC_PREFIX, &altEscPrefix);

	ghostty_key_event_set_action(fKeyEvent, action);
	ghostty_key_event_set_key(fKeyEvent, key);
	ghostty_key_event_set_mods(fKeyEvent, mods);
	ghostty_key_event_set_consumed_mods(fKeyEvent, consumedMods);
	GhosttyString utf8String;
	utf8String.ptr = (const uint8_t*)utf8;
	utf8String.len = utf8Len;
	ghostty_key_event_set_utf8(fKeyEvent, utf8String);
	ghostty_key_event_set_unshifted_codepoint(fKeyEvent,
		unshiftedCodepoint);

	size_t written = 0;
	GhosttyResult result = ghostty_key_encoder_encode(fKeyEncoder, fKeyEvent,
		buffer, bufferLen, &written);
	if (result == GHOSTTY_SUCCESS)
		return written;
	if (result == GHOSTTY_OUT_OF_SPACE)
		return written;
	return 0;
}


size_t
GhosttyVT::EncodeMouse(GhosttyMouseAction action, GhosttyMouseButton button,
	GhosttyMods mods, float x, float y, bool anyButtonPressed,
	uint8_t* buffer, size_t bufferLen)
{
	if (fTerminal == NULL || fMouseEncoder == NULL || fMouseEvent == NULL)
		return 0;

	// Sync tracking mode and output format from the terminal.
	Lock();
	ghostty_mouse_encoder_set_from_terminal(fMouseEncoder, fTerminal);
	Unlock();

	// Geometry used to turn surface pixel positions into cell (or
	// terminal-pixel) coordinates. Cell dimensions must be non-zero.
	uint32 cellWidth = fCellWidthPx > 0 ? fCellWidthPx : 1;
	uint32 cellHeight = fCellHeightPx > 0 ? fCellHeightPx : 1;
	int columns = Columns();
	int rows = Rows();

	GhosttyMouseEncoderSize size = GHOSTTY_INIT_SIZED(GhosttyMouseEncoderSize);
	size.screen_width = (uint32)(columns > 0 ? columns : 1) * cellWidth;
	size.screen_height = (uint32)(rows > 0 ? rows : 1) * cellHeight;
	size.cell_width = cellWidth;
	size.cell_height = cellHeight;
	size.padding_top = 0;
	size.padding_bottom = 0;
	size.padding_left = 0;
	size.padding_right = 0;
	ghostty_mouse_encoder_set(fMouseEncoder,
		GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &size);

	bool anyPressed = anyButtonPressed;
	ghostty_mouse_encoder_set(fMouseEncoder,
		GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &anyPressed);

	ghostty_mouse_event_set_action(fMouseEvent, action);
	if (button == GHOSTTY_MOUSE_BUTTON_UNKNOWN)
		ghostty_mouse_event_clear_button(fMouseEvent);
	else
		ghostty_mouse_event_set_button(fMouseEvent, button);
	ghostty_mouse_event_set_mods(fMouseEvent, mods);
	GhosttyMousePosition position;
	position.x = x;
	position.y = y;
	ghostty_mouse_event_set_position(fMouseEvent, position);

	size_t written = 0;
	GhosttyResult result = ghostty_mouse_encoder_encode(fMouseEncoder,
		fMouseEvent, buffer, bufferLen, &written);
	if (result == GHOSTTY_SUCCESS)
		return written;
	if (result == GHOSTTY_OUT_OF_SPACE)
		return written;
	return 0;
}


size_t
GhosttyVT::EncodePaste(char* data, size_t len, bool bracketed,
	uint8_t* buffer, size_t bufferLen)
{
	if (data == NULL || buffer == NULL)
		return 0;

	size_t written = 0;
	GhosttyResult result = ghostty_paste_encode(data, len, bracketed,
		buffer, bufferLen, &written);
	if (result == GHOSTTY_SUCCESS)
		return written;
	return 0;
}


bool
GhosttyVT::_ScreenPosToGridRef(int32 x, int32 y, GhosttyGridRef& ref) const
{
	if (fTerminal == NULL || x < 0 || y < 0)
		return false;

	GhosttyPoint point;
	point.tag = GHOSTTY_POINT_TAG_SCREEN;
	point.value.coordinate.x = (uint16_t)x;
	point.value.coordinate.y = (uint32_t)y;

	ref = GhosttyGridRef{ NULL, 0, 0 };
	return ghostty_terminal_grid_ref(fTerminal, point, &ref)
		== GHOSTTY_SUCCESS;
}


bool
GhosttyVT::_GridRefToScreenPos(const GhosttyGridRef& ref, TermPos& pos) const
{
	if (fTerminal == NULL)
		return false;

	GhosttyPointCoordinate coordinate;
	if (ghostty_terminal_point_from_grid_ref(fTerminal, &ref,
			GHOSTTY_POINT_TAG_SCREEN, &coordinate) != GHOSTTY_SUCCESS) {
		return false;
	}

	pos.SetTo((int32)coordinate.x, (int32)coordinate.y);
	return true;
}


bool
GhosttyVT::_SelectionToRange(const GhosttySelection& sel, TermPos& start,
	TermPos& end) const
{
	TermPos first, last;
	if (!_GridRefToScreenPos(sel.start, first)
		|| !_GridRefToScreenPos(sel.end, last)) {
		return false;
	}

	if (last < first)
		std::swap(first, last);

	// libghostty selections are inclusive on both ends; our ranges are
	// exclusive at the end.
	start = first;
	end = TermPos(last.x + 1, last.y);
	return true;
}


bool
GhosttyVT::SelectionText(const TermPos& start, const TermPos& end,
	BString& text) const
{
	text.SetTo("");

	if (fTerminal == NULL || !(start < end))
		return false;

	fLocker.Lock();

	bool result = false;

	GhosttySelection selection;
	memset(&selection, 0, sizeof(selection));
	if (_ScreenPosToGridRef(start.x, start.y, selection.start)) {
		// The range end is exclusive; the selection end cell is the cell
		// just before it.
		TermPos inclusive(end);
		if (inclusive.x > 0) {
			inclusive.x--;
		} else {
			inclusive.y--;
			inclusive.x = Columns() - 1;
		}

		if (inclusive.y >= start.y
			&& _ScreenPosToGridRef(inclusive.x, inclusive.y,
				selection.end)) {
			selection.rectangle = false;

			GhosttyFormatter formatter = NULL;
			if (ghostty_formatter_terminal_new(NULL, &formatter, fTerminal)
					== GHOSTTY_SUCCESS) {
				GhosttyFormatterFormat emit = GHOSTTY_FORMATTER_FORMAT_PLAIN;
				ghostty_formatter_set(formatter,
					GHOSTTY_FORMATTER_OPT_EMIT, &emit);
				bool unwrap = true;
				ghostty_formatter_set(formatter,
					GHOSTTY_FORMATTER_OPT_UNWRAP, &unwrap);
				bool trim = true;
				ghostty_formatter_set(formatter,
					GHOSTTY_FORMATTER_OPT_TRIM, &trim);
				ghostty_formatter_set(formatter,
					GHOSTTY_FORMATTER_OPT_SELECTION, &selection);

				size_t needed = 0;
				GhosttyResult formatResult = ghostty_formatter_format_buf(
					formatter, NULL, 0, &needed);
				if (formatResult == GHOSTTY_SUCCESS) {
					// Empty output.
					result = true;
				} else if (formatResult == GHOSTTY_OUT_OF_SPACE
					&& needed > 0) {
					uint8_t* buffer = new(std::nothrow) uint8_t[needed];
					if (buffer != NULL) {
						size_t written = 0;
						if (ghostty_formatter_format_buf(formatter, buffer,
								needed, &written) == GHOSTTY_SUCCESS) {
							text.SetTo((const char*)buffer, (int32)written);
							result = true;
						}
						delete[] buffer;
					}
				}

				ghostty_formatter_free(formatter);
			}
		}
	}

	fLocker.Unlock();
	return result;
}


void
GhosttyVT::ScrollViewport(GhosttyTerminalScrollViewportTag tag, intptr_t value)
{
	if (fTerminal == NULL)
		return;

	GhosttyTerminalScrollViewport behavior;
	memset(&behavior, 0, sizeof(behavior));
	behavior.tag = tag;
	switch (tag) {
		case GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA:
			behavior.value.delta = value;
			break;
		case GHOSTTY_TERMINAL_SCROLL_VIEWPORT_ROW:
			behavior.value.row = (size_t)value;
			break;
		case GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA_PROMPT:
			behavior.value.delta_prompt = value;
			break;
		case GHOSTTY_TERMINAL_SCROLL_VIEWPORT_TOP:
		case GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM:
		default:
			break;
	}

	Lock();
	ghostty_terminal_scroll_viewport(fTerminal, behavior);
	Unlock();
}


bool
GhosttyVT::GetScrollbar(GhosttyTerminalScrollbar& bar)
{
	memset(&bar, 0, sizeof(bar));
	if (fTerminal == NULL)
		return false;

	Lock();
	bool result = ghostty_terminal_get(fTerminal,
		GHOSTTY_TERMINAL_DATA_SCROLLBAR, &bar) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


bool
GhosttyVT::SetSelection(const GhosttySelection& selection)
{
	if (fTerminal == NULL)
		return false;

	Lock();
	bool result = ghostty_terminal_set(fTerminal,
		GHOSTTY_TERMINAL_OPT_SELECTION, &selection) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


void
GhosttyVT::ClearSelection()
{
	if (fTerminal == NULL)
		return;

	Lock();
	ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_SELECTION, NULL);
	Unlock();
}


bool
GhosttyVT::GetSelection(GhosttySelection& selection)
{
	memset(&selection, 0, sizeof(selection));
	if (fTerminal == NULL)
		return false;

	Lock();
	bool result = ghostty_terminal_get(fTerminal,
		GHOSTTY_TERMINAL_DATA_SELECTION, &selection) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


bool
GhosttyVT::SelectAll(GhosttySelection& selection)
{
	memset(&selection, 0, sizeof(selection));
	if (fTerminal == NULL)
		return false;

	Lock();
	bool result = ghostty_terminal_select_all(fTerminal, &selection)
		== GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


TermPos
GhosttyVT::_ReadCursorPos() const
{
	GhosttyRenderStateCursor cursor = GHOSTTY_INIT_SIZED(
		GhosttyRenderStateCursor);
	if (ghostty_render_state_get(fRenderState,
			GHOSTTY_RENDER_STATE_DATA_CURSOR, &cursor) == GHOSTTY_SUCCESS
		&& cursor.viewport_has_value) {
		return TermPos((int32)cursor.viewport_x, (int32)cursor.viewport_y);
	}
	return TermPos(-1, -1);
}


bool
GhosttyVT::SelectionRange(TermPos& start, TermPos& end)
{
	GhosttySelection selection;
	if (!GetSelection(selection))
		return false;
	return _SelectionToRange(selection, start, end);
}


bool
GhosttyVT::SelectionToRange(const GhosttySelection& selection, TermPos& start,
	TermPos& end) const
{
	return _SelectionToRange(selection, start, end);
}


void
GhosttyVT::SetSelectionRange(const TermPos& start, const TermPos& end)
{
	if (fTerminal == NULL)
		return;

	if (!(start < end)) {
		ClearSelection();
		return;
	}

	Lock();

	GhosttySelection selection;
	memset(&selection, 0, sizeof(selection));
	bool ok = _ScreenPosToGridRef(start.x, start.y, selection.start);
	if (ok) {
		// The range end is exclusive; the selection end cell is the cell
		// just before it.
		int32 columns = Columns();
		TermPos inclusive(end);
		if (inclusive.x > 0) {
			inclusive.x--;
		} else {
			inclusive.y--;
			inclusive.x = columns - 1;
		}

		// Walk back until we find a valid cell (the end may be past the
		// last written cell of a row).
		ok = false;
		while (inclusive.y >= start.y) {
			if (inclusive.x < 0) {
				inclusive.y--;
				inclusive.x = columns - 1;
				continue;
			}
			if (_ScreenPosToGridRef(inclusive.x, inclusive.y,
					selection.end)) {
				ok = true;
				break;
			}
			inclusive.x--;
		}
	}

	if (ok) {
		selection.rectangle = false;
		ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_SELECTION,
			&selection);
	} else {
		ghostty_terminal_set(fTerminal, GHOSTTY_TERMINAL_OPT_SELECTION, NULL);
	}

	Unlock();
}


void
GhosttyVT::SetScrollbackMaxLines(int32 lines)
{
	if (fTerminal == NULL)
		return;

	size_t maxLines = lines > 0 ? (size_t)lines : SIZE_MAX;
	Lock();
	ghostty_terminal_set(fTerminal,
		GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &maxLines);
	Unlock();
}


bool
GhosttyVT::SearchSetNeedle(const char* needle)
{
	if (fSearch == NULL)
		return false;

	Lock();
	GhosttyString string = { (const uint8_t*)needle,
		needle != NULL ? strlen(needle) : 0 };
	bool result = ghostty_search_set(fSearch, GHOSTTY_SEARCH_OPT_NEEDLE,
		&string) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


bool
GhosttyVT::SearchRun()
{
	if (fSearch == NULL)
		return false;

	Lock();
	bool result = true;
	for (int round = 0; round < 1000; round++) {
		if (ghostty_search_feed(fSearch) != GHOSTTY_SUCCESS) {
			result = false;
			break;
		}

		GhosttySearchStatus status = GHOSTTY_SEARCH_STATUS_RUNNING;
		for (int i = 0; i < 100000; i++) {
			if (ghostty_search_tick(fSearch, &status) != GHOSTTY_SUCCESS) {
				result = false;
				break;
			}
			if (status != GHOSTTY_SEARCH_STATUS_RUNNING)
				break;
		}
		if (!result || status == GHOSTTY_SEARCH_STATUS_COMPLETE)
			break;
	}
	Unlock();
	return result;
}


bool
GhosttyVT::SearchSelectNext()
{
	if (fSearch == NULL)
		return false;

	Lock();
	bool result = ghostty_search_select_next(fSearch) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


bool
GhosttyVT::SearchSelectPrev()
{
	if (fSearch == NULL)
		return false;

	Lock();
	bool result = ghostty_search_select_prev(fSearch) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


bool
GhosttyVT::SearchSelectedMatch(GhosttySelection& selection)
{
	memset(&selection, 0, sizeof(selection));
	if (fSearch == NULL)
		return false;

	Lock();
	bool result = ghostty_search_get(fSearch,
		GHOSTTY_SEARCH_DATA_SELECTED_MATCH, &selection) == GHOSTTY_SUCCESS;
	Unlock();
	return result;
}


bool
GhosttyVT::_ClampViewportPos(int32 x, int32 y, int32& clampedX,
	int32& clampedY) const
{
	int32 columns = Columns();
	int32 rows = Rows();
	if (columns <= 0 || rows <= 0)
		return false;

	clampedX = x < 0 ? 0 : (x >= columns ? columns - 1 : x);
	clampedY = y < 0 ? 0 : (y >= rows ? rows - 1 : y);
	return true;
}


bool
GhosttyVT::_ViewportPosToGridRef(int32 x, int32 y, GhosttyGridRef& ref) const
{
	if (fTerminal == NULL)
		return false;

	int32 clampedX, clampedY;
	if (!_ClampViewportPos(x, y, clampedX, clampedY))
		return false;

	GhosttyPoint point;
	point.tag = GHOSTTY_POINT_TAG_VIEWPORT;
	point.value.coordinate.x = (uint16_t)clampedX;
	point.value.coordinate.y = (uint32_t)clampedY;

	ref = GhosttyGridRef{ NULL, 0, 0 };
	return ghostty_terminal_grid_ref(fTerminal, point, &ref)
		== GHOSTTY_SUCCESS;
}


void
GhosttyVT::GestureReset()
{
	if (fGesture == NULL || fTerminal == NULL)
		return;

	Lock();
	ghostty_selection_gesture_reset(fGesture, fTerminal);
	Unlock();
}


bool
GhosttyVT::GesturePress(int32 viewportX, int32 viewportY, double x, double y,
	int32 clicks, GhosttySelection& out)
{
	memset(&out, 0, sizeof(out));
	if (fGesture == NULL || fGesturePress == NULL || fTerminal == NULL)
		return false;

	if (clicks < 1)
		clicks = 1;
	if (clicks > 3)
		clicks = 3;

	Lock();

	GhosttyGridRef ref;
	if (!_ViewportPosToGridRef(viewportX, viewportY, ref)) {
		Unlock();
		return false;
	}

	GhosttySurfacePosition position;
	position.x = x;
	position.y = y;

	// The platform supplies the click count (Haiku's app_server computes
	// it from the mouse preferences), so the gesture's own timing is
	// bypassed: each press in the loop counts as an immediate repeat.
	uint64_t timeNs = 0;
	uint64_t repeatIntervalNs = UINT64_MAX;
	double repeatDistance = 1e9;

	ghostty_selection_gesture_reset(fGesture, fTerminal);

	bool result = false;
	for (int32 i = 0; i < clicks; i++) {
		ghostty_selection_gesture_event_set(fGesturePress,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
		ghostty_selection_gesture_event_set(fGesturePress,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &position);
		ghostty_selection_gesture_event_set(fGesturePress,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_TIME_NS, &timeNs);
		ghostty_selection_gesture_event_set(fGesturePress,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REPEAT_INTERVAL_NS,
			&repeatIntervalNs);
		ghostty_selection_gesture_event_set(fGesturePress,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REPEAT_DISTANCE,
			&repeatDistance);

		GhosttySelection selection;
		memset(&selection, 0, sizeof(selection));
		GhosttyResult r = ghostty_selection_gesture_event(fGesture,
			fTerminal, fGesturePress, &selection);
		if (r == GHOSTTY_SUCCESS) {
			out = selection;
			result = true;
		} else {
			result = false;
		}
	}

	Unlock();
	return result;
}


bool
GhosttyVT::GestureDrag(int32 viewportX, int32 viewportY, double x, double y,
	GhosttySelection& out, GhosttySelectionGestureAutoscroll& autoscroll)
{
	memset(&out, 0, sizeof(out));
	autoscroll = GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE;
	if (fGesture == NULL || fGestureDrag == NULL || fTerminal == NULL)
		return false;

	Lock();

	GhosttyGridRef ref;
	if (!_ViewportPosToGridRef(viewportX, viewportY, ref)) {
		Unlock();
		return false;
	}

	GhosttySurfacePosition position;
	position.x = x;
	position.y = y;

	GhosttySelectionGestureGeometry geometry;
	geometry.columns = (uint32_t)Columns();
	geometry.cell_width = fCellWidthPx > 0 ? fCellWidthPx : 1;
	geometry.padding_left = 0;
	geometry.screen_height = fCellHeightPx > 0
		? (uint32_t)Rows() * fCellHeightPx : 1;

	ghostty_selection_gesture_event_set(fGestureDrag,
		GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
	ghostty_selection_gesture_event_set(fGestureDrag,
		GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &position);
	ghostty_selection_gesture_event_set(fGestureDrag,
		GHOSTTY_SELECTION_GESTURE_EVENT_OPT_GEOMETRY, &geometry);

	GhosttySelection selection;
	memset(&selection, 0, sizeof(selection));
	GhosttyResult r = ghostty_selection_gesture_event(fGesture, fTerminal,
		fGestureDrag, &selection);
	if (r == GHOSTTY_SUCCESS)
		out = selection;

	ghostty_selection_gesture_get(fGesture, fTerminal,
		GHOSTTY_SELECTION_GESTURE_DATA_AUTOSCROLL, &autoscroll);

	Unlock();
	return r == GHOSTTY_SUCCESS;
}


void
GhosttyVT::GestureRelease(int32 viewportX, int32 viewportY)
{
	if (fGesture == NULL || fGestureRelease == NULL || fTerminal == NULL)
		return;

	Lock();

	GhosttyGridRef ref;
	if (_ViewportPosToGridRef(viewportX, viewportY, ref)) {
		ghostty_selection_gesture_event_set(fGestureRelease,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
	} else {
		ghostty_selection_gesture_event_set(fGestureRelease,
			GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, NULL);
	}

	ghostty_selection_gesture_event(fGesture, fTerminal, fGestureRelease,
		NULL);

	Unlock();
}


bool
GhosttyVT::GestureAutoscrollTick(int32 viewportX, int32 viewportY, double x,
	double y, GhosttySelection& out,
	GhosttySelectionGestureAutoscroll& autoscroll)
{
	memset(&out, 0, sizeof(out));
	autoscroll = GHOSTTY_SELECTION_GESTURE_AUTOSCROLL_NONE;
	if (fGesture == NULL || fGestureAutoscrollTick == NULL
		|| fTerminal == NULL) {
		return false;
	}

	Lock();

	int32 clampedX, clampedY;
	if (!_ClampViewportPos(viewportX, viewportY, clampedX, clampedY)) {
		Unlock();
		return false;
	}

	GhosttyPointCoordinate viewport;
	viewport.x = (uint16_t)clampedX;
	viewport.y = (uint32_t)clampedY;

	GhosttySurfacePosition position;
	position.x = x;
	position.y = y;

	GhosttySelectionGestureGeometry geometry;
	geometry.columns = (uint32_t)Columns();
	geometry.cell_width = fCellWidthPx > 0 ? fCellWidthPx : 1;
	geometry.padding_left = 0;
	geometry.screen_height = fCellHeightPx > 0
		? (uint32_t)Rows() * fCellHeightPx : 1;

	ghostty_selection_gesture_event_set(fGestureAutoscrollTick,
		GHOSTTY_SELECTION_GESTURE_EVENT_OPT_VIEWPORT, &viewport);
	ghostty_selection_gesture_event_set(fGestureAutoscrollTick,
		GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &position);
	ghostty_selection_gesture_event_set(fGestureAutoscrollTick,
		GHOSTTY_SELECTION_GESTURE_EVENT_OPT_GEOMETRY, &geometry);

	GhosttySelection selection;
	memset(&selection, 0, sizeof(selection));
	GhosttyResult r = ghostty_selection_gesture_event(fGesture, fTerminal,
		fGestureAutoscrollTick, &selection);
	if (r == GHOSTTY_SUCCESS)
		out = selection;

	ghostty_selection_gesture_get(fGesture, fTerminal,
		GHOSTTY_SELECTION_GESTURE_DATA_AUTOSCROLL, &autoscroll);

	Unlock();
	return r == GHOSTTY_SUCCESS;
}
