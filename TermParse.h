/*
 * Copyright 2013, Haiku, Inc. All rights reserved.
 * Copyright (c) 2003-4 Kian Duffy <myob@users.sourceforge.net>
 * Parts Copyright (C) 1998,99 Kazuho Okui and Takashi Murai.
 *
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Kian Duffy, myob@users.sourceforge.net
 *		Siarzhuk Zharski, zharik@gmx.li
 */
#ifndef TERMPARSE_H
#define TERMPARSE_H


#include "TermConst.h"

#include <OS.h>


#define READ_BUF_SIZE 2048
	// pty read buffer size


class GhosttyVT;
class TerminalBuffer;


/*!
	Reads the PTY and feeds the bytes to libghostty-vt.

	Formerly this class also contained the built-in VT escape sequence
	parser. That is now done by libghostty-vt (see GhosttyVT), so this
	is reduced to a reader thread that forwards PTY output into
	GhosttyVT::Write() and reports EOF/errors to the TerminalBuffer
	listener (so the window can quit).
*/
class TermParse {
public:
	TermParse(int fd);
	~TermParse();

	status_t StartThreads(GhosttyVT* vt, TerminalBuffer* buffer);
	status_t StopThreads();

private:
	status_t _InitPtyReader();
	void _StopPtyReader();

	int32 PtyReader();

	static int32 _ptyreader_thread(void*);

private:
	int fFd;

	thread_id fReaderThread;

	uint fBufferPosition;
	uchar fReadBuffer[READ_BUF_SIZE];
	int32 fReadBufferSize;

	GhosttyVT* fVT;
	TerminalBuffer* fBuffer;

	bool fQuitting;
};

#endif // TERMPARSE_H
