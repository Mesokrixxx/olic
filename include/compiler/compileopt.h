#pragma once

#include "shic/memory/allocator.h"
#include "shic/types/stringview.h"

typedef enum : u8 {
	COMPILE_DEBUG,
	COMPILE_RELEASE,
} CompileMode;

typedef struct {
	const char *outPath;
	bool emitObj;
	bool noEntry;
	CompileMode mode;
} CompileOptions;

void compileopt_init(Allocator *allocator);
u8 compileopt_set(CompileOptions *dest, const StringView arg, const char **nextArgs);
void compileopt_end();
