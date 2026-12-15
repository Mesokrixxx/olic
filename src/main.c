#include "shic/debug/log.h"
#include "shic/error/error.h"
#include "compiler/general.h"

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
	compiler_init();

	bool allOk = true;
	
	for (int i = 1; i < argc; i++) {
		if (!compileFile(argv[i]))
			allOk = false;
	}

	compiler_end();
	return allOk ? 0 : 1;
}
