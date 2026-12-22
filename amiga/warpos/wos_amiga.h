// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The Amiga headers for the WarpOS build. AmigaOS structures are laid out for the 68k (2-byte alignment) and PowerPC
// GCC aligns to 4, so every OS header is read inside #pragma pack(2): include them only through this file, after the
// program's own headers and the C++ library's (the pragma must not reach those).
#ifndef _WARPOS_WOS_AMIGA_H_
#define _WARPOS_WOS_AMIGA_H_

#pragma pack(push, 2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <exec/io.h>
#include <dos/dos.h>
#include <dos/var.h>
#include <devices/inputevent.h>
#include <devices/keymap.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/keymap.h>
#include <powerpc/powerpc.h>
#include <powerpc/powerpc_protos.h>
#pragma pack(pop)

#endif  // _WARPOS_WOS_AMIGA_H_
