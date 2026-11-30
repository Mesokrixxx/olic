#include "shic/debug/assert.h"
#include "shic/io/file.h"
#include "shic/memory/mallocator.h"
#include "shic/error/error.h"
#include "shic/core/fnattrib.h"
#include "compiler/parser.h"

Allocator *g_allocator = allocator(&g_mallocator);

File *file;
Lexer *lexer;
Parser *parser;

static execOnInit void constructor() {
	file = file_create(g_allocator, nullptr);
	lexer = lexer_create(g_allocator);
	parser = parser_create(g_allocator);
}

static execOnExit void destructor() {
	parser_destroy(parser);
	lexer_destroy(lexer);
	file_destroy(file);
}

static bool compileFile(const char *inPath) {
	log("Compiling {}", inPath);
	
	file_pathSet(file, inPath);
	if (!file_load(file)) {
		error("[{}] {}", inPath, error_get());
		return false;
	}

	if (!lexer_tokenize(lexer, file, inPath))
		return false;
	log("--- LEXER ---");
	lexer_dump(lexer);

	if (!parser_parse(parser, lexer, inPath))
		return false;
	log("--- PARSER ---");
	parser_dump(parser);
	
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
