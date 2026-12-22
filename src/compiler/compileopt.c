#include "compiler/compileopt.h"
#include "shic/container/map.h"
#include "shic/error/error.h"

#define _OPTIONS_LIST(X) \
	X("-o", out) \
	X("-c", isObj) \
	X("-release", isRelease) \
	X("-debug", isDebug) \
	X("-no-entry", noEntry)

typedef u8 (*OptionCallback)(CompileOptions *, const char **);

Map *OPTIONS;

static u8 outOption(CompileOptions *dest, const char **nextArgs) {
	dest->outPath = *nextArgs;
	if (!dest->outPath) {
		error_set("expected path after -o option");
		return false;
	}
	return 2;
}

static u8 isObjOption(CompileOptions *dest, const char **) {
	dest->emitObj = true;
	return 1;
}

static u8 isReleaseOption(CompileOptions *dest, const char **) {
	dest->mode = COMPILE_RELEASE;
	return 1;
}

static u8 isDebugOption(CompileOptions *dest, const char **) {
	dest->mode = COMPILE_DEBUG;
	return 1;
}

static u8 noEntryOption(CompileOptions *dest, const char **) {
	dest->noEntry = true;
	return 1;
}

void compileopt_init(Allocator *allocator) {
	OPTIONS = 
		map_create(
			allocator,
			sizeof(StringView), sizeof(OptionCallback),
			map_stringviewHash, map_stringviewCmp);

#define X(name, callback) map_insert(OPTIONS, &(STRINGVIEW(name)), &(OptionCallback){ CONCAT(callback, Option) });
	_OPTIONS_LIST(X)
#undef X
}

u8 compileopt_set(CompileOptions *dest, const StringView arg, const char **nextArgs) {
	OptionCallback *callbackPtr = map_get(OPTIONS, &arg);

	if (!callbackPtr) {
		error_set("unknown compiler option '{}'", arg);
		return 0;
	}
	return (*callbackPtr)(dest, nextArgs);
}

void compileopt_end() {
	map_destroy(OPTIONS);
}
