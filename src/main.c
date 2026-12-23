#include "shic/debug/assert.h"
#include "shic/error/error.h"
#include "shic/core/cmd.h"
#include "compiler/general.h"
#include <string.h>

#define PATH_TO_OLICRT "olib/olicrt.o"

static bool oliToObj(CompileOptions *opt, const char *inPath) {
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

	if (!resolver_resolve(resolver, parser, inPath, opt))
		return false;
	// log("--- PARSER POST RESOLVE ---");
	// parser_dump(parser);

	ir_translate(ircontext, parser);
	assert(ir_verify(ircontext), 
		"IR\n{}", error_get());
	// log("--- IR ---");
	// ir_dump(ircontext);

	if (opt->mode == COMPILE_RELEASE) {
		assert(ir_optimize(ircontext),
			"IR OPTIMIZATION\n{}", error_get());
		// log("--- OPTIMIZED IR ---");
		// ir_dump(ircontext);
	}

	assert(ir_emit(ircontext, objPath), 
		"EMIT\n{}", error_get());
	return true;
}

static bool compileFile(CompileOptions *opt, const char *inPath) {
	StringView extension = stringview(strrchr(inPath, '.'));
	bool isOliFile = false;

	string_clear(objPath);
	if (!stringview_eq(extension, STRINGVIEW(".o"))) {
		isOliFile = true;
		if (opt->emitObj && opt->outPath)
			string_appendCstr(&objPath, opt->outPath);
		else {
			if (extension.str)
				string_appendCstr(&objPath, inPath, extension.str - inPath);
			else
				string_appendCstr(&objPath, inPath);
			string_appendCstr(&objPath, ".o");
		}
		if (!oliToObj(opt, inPath))
			return false;
	}
	else
		string_appendCstr(&objPath, inPath);
	
	if (!opt->emitObj) {
		string_clear(progPath);
		if (opt->outPath)
			string_appendCstr(&progPath, opt->outPath);
		else
			string_appendCstr(&progPath, "a.out");

		char **argv;
		if (opt->noEntry)
			argv = (char *[]){ "cc", objPath, "-o", progPath, nullptr };
		else
			argv = (char *[]){ "cc", PATH_TO_OLICRT, objPath, "-o", progPath, nullptr };

		if (!cmd_runCapture(argv, 2, &tmpString)) {
			const char *error = 
				error_get();
			error("failed to link program\n{}", *error ? error : tmpString);
			return false;
		}

		if (isOliFile) {
			char *argv[] = { "rm", "-f", objPath, nullptr };

			if (!cmd_runCapture(argv, 2, &tmpString)) {
				const char *error = 
					error_get();
				error("failed to remove temporary file\n{}", *error ? error : tmpString);
				return false;
			}
		}
	}
	return true;
}

int main(int argc, const char **argv) {
	compiler_init();

	bool allOk = true;
	
	CompileOptions opt = { 0 };
	const char *inPath = nullptr;

	int i = 1;
	while (i < argc) {
		const char *argCstr = argv[i];
		StringView arg = stringview(argCstr);

		if (arg.str[0] == '-') {
			u8 toConsume = compileopt_set(&opt, arg, argv + i + 1);
			
			if (toConsume) {
				i += toConsume;
				continue ;
			}
			error("{}", error_get());
			allOk = false;
			goto end;
		}

		inPath = argCstr;
		i++;
	}

	if (!inPath) {
		error("no input file");
		allOk = false;
		goto end;
	}

	if (!compileFile(&opt, inPath))
		allOk = false;
	
end:;
	compiler_end();
	return allOk ? 0 : 1;
}
