#include "shic/debug/assert.h"
#include "shic/io/file.h"
#include "shic/memory/mallocator.h"
#include "shic/error/error.h"
#include "compiler/lexer.h"

Allocator *g_allocator = allocator(&g_mallocator);

static File *loadFile(const char *path) {
	File *file = file_create(g_allocator, path);
	
	if (!file_load(file)) {
		error("failed to load '{}': {}",
			path, error_get());
		file_destroy(file);
		return nullptr;
	}
	return file;
}

static Lexer *lexFile(File *file) {
	Lexer *lexer = lexer_create(g_allocator);

	if (!lexer_tokenize(lexer, file)) {
		file_destroy(file);
		lexer_destroy(lexer);
		return nullptr;
	}
	return lexer;
}

static bool compileFile(const char *inPath) {
	log("Compiling {}", inPath);
	File *inFile = loadFile(inPath);
	if (!inFile)
		return false;

	Lexer *lexer = lexFile(inFile);
	if (!lexer)
		return false;
	log("--- LEXER ---");
	lexer_dump(lexer);
	
	return true;
}

int main(int argc, char **argv) {
	char *inFilePath = nullptr;
	
	for (int i = 1; i < argc; i++) {
		inFilePath = argv[i];
	}

	assert(inFilePath, 
		"no input file");
	return compileFile(inFilePath) ? 0 : 1;
}
