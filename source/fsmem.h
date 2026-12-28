// Reads and writes FS's memory through kaiHEN's RO service. fsmemAccess is the only way to write to it.
#pragma once

#include <stdbool.h>

#include "plan.h"

typedef void (*FsmemLog)(const char *fmt, ...);

// Connects to RO, finds FS's text and checks its code against the plan's.
bool fsmemOpen(FsmemLog log);
void fsmemClose(void);

// Returns true if fsmemOpen failed because this is another build of FS. Trying again won't help then.
bool fsmemIsOther(void);

// Copies all of FS's writable data that RO can read. The next call replaces the copy.
const Memory *fsmemRead(void);

// Its writes go through ouncehenReplaceFsMutable, which only writes if the old bytes are the expected ones.
const FsAccess *fsmemAccess(void);

// Returns how many bytes the last fsmemRead couldn't read.
u64 fsmemUnread(void);
