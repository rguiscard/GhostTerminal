/*
 * Copyright 2001-2024, Haiku, Inc. All rights reserved.
 * Copyright (c) 2003-4 Kian Duffy <myob@users.sourceforge.net>
 * Parts Copyright (C) 1998,99 Kazuho Okui and Takashi Murai.
 *
 * Distributed under the terms of the MIT license.
 *
 * Authors:
 *		Kian Duffy, myob@users.sourceforge.net
 *		Simon South, simon@simonsouth.net
 *		Siarzhuk Zharski, zharik@gmx.li
 */


//! PTY reader: forwards raw PTY output to libghostty-vt.


#include "TermParse.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <Autolock.h>

#include "GhosttyVT.h"
#include "TerminalBuffer.h"


TermParse::TermParse(int fd)
	:
	fFd(fd),
	fReaderThread(-1),
	fBufferPosition(0),
	fReadBufferSize(0),
	fVT(NULL),
	fBuffer(NULL),
	fQuitting(true)
{
	memset(fReadBuffer, 0, READ_BUF_SIZE);
}


TermParse::~TermParse()
{
	StopThreads();
}


status_t
TermParse::StartThreads(GhosttyVT* vt, TerminalBuffer* buffer)
{
	if (fVT != NULL || fBuffer != NULL)
		return B_ERROR;

	fQuitting = false;
	fVT = vt;
	fBuffer = buffer;

	status_t status = _InitPtyReader();
	if (status < B_OK) {
		fVT = NULL;
		fBuffer = NULL;
		return status;
	}

	return B_OK;
}


status_t
TermParse::StopThreads()
{
	if (fVT == NULL && fBuffer == NULL)
		return B_ERROR;

	fQuitting = true;

	_StopPtyReader();

	fVT = NULL;
	fBuffer = NULL;

	return B_OK;
}


//! Initialize and spawn PtyReader thread.
status_t
TermParse::_InitPtyReader()
{
	if (fReaderThread >= 0)
		return B_ERROR;

	fReaderThread = spawn_thread(_ptyreader_thread, "PtyReader",
		B_NORMAL_PRIORITY, this);
	if (fReaderThread < 0)
		return fReaderThread;

	resume_thread(fReaderThread);

	return B_OK;
}


void
TermParse::_StopPtyReader()
{
	if (fReaderThread >= 0) {
		suspend_thread(fReaderThread);

		status_t status;
		wait_for_thread(fReaderThread, &status);

		fReaderThread = -1;
	}
}


//! Get data from pty device and feed it to libghostty-vt.
int32
TermParse::PtyReader()
{
	while (!fQuitting) {
		uchar buf[READ_BUF_SIZE];
		ssize_t nread = read(fFd, buf, sizeof(buf));
		if (nread <= 0) {
			if (fBuffer != NULL)
				fBuffer->NotifyQuit(errno);
			return B_OK;
		}

		if (fVT != NULL) {
			fVT->Lock();
			fVT->Write(buf, (size_t)nread);
			fVT->Unlock();
		}

		if (fBuffer != NULL)
			fBuffer->NotifyBufferChanged();
	}

	return B_OK;
}


int32
TermParse::_ptyreader_thread(void* data)
{
	TermParse* parser = (TermParse*)data;
	return parser->PtyReader();
}
