#include "shic/debug/assert.h"
#include "shic/io/file.h"
#include "shic/memory/mallocator.h"
#include "shic/error/error.h"
#include "shic/core/fnattrib.h"
#include "compiler/resolver.h"
#include "compiler/ir.h"

Allocator *g_allocator = allocator(&g_mallocator);

File *file;
Lexer *lexer;
Parser *parser;
Resolver *resolver;

static execOnInit void constructor() {
	file = file_create(g_allocator, nullptr);
	lexer = lexer_create(g_allocator);
	parser = parser_create(g_allocator);
	resolver = resolver_create(g_allocator);
}

static execOnExit void destructor() {
	resolver_destroy(resolver);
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
	// log("--- LEXER ---");
	// lexer_dump(lexer);

	if (!parser_parse(parser, lexer, inPath))
		return false;
	// log("--- PARSER ---");
	// parser_dump(parser);

	if (!resolver_resolve(resolver, parser, inPath))
		return false;
	log("--- PARSER POST RESOLVE ---");
	parser_dump(parser);

	return ir_translate(g_allocator, parser);
}

int main(int argc, char **argv) {
	bool allOk = true;
	
	for (int i = 1; i < argc; i++) {
		if (!compileFile(argv[i]))
			allOk = false;
	}

	return allOk ? 0 : 1;
}
