#include "compiler/general.h"
#include "shic/memory/mallocator.h"
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>

Allocator *g_allocator = allocator(&g_mallocator);

String tmpString;
String objPath;
String progPath;
File *file;
Lexer *lexer;
Parser *parser;
Resolver *resolver;
IRContext *ircontext;

void compiler_init() {
	LLVMInitializeAllTargetInfos();
	LLVMInitializeAllTargets();
	LLVMInitializeAllTargetMCs();
	LLVMInitializeAllAsmPrinters();
	LLVMInitializeAllAsmParsers();

	string_init(g_allocator, &tmpString, nullptr, 512);
	string_init(g_allocator, &objPath, nullptr, 512);
	string_init(g_allocator, &progPath, nullptr, 512);
	file = file_create(g_allocator, nullptr);
	lexer = lexer_create(g_allocator);
	parser = parser_create(g_allocator);
	resolver = resolver_create(g_allocator);
	ircontext = ircontext_create(g_allocator);
	compileopt_init(g_allocator);
}

void compiler_end() {
	compileopt_end();
	ircontext_destroy(ircontext);
	resolver_destroy(resolver);
	parser_destroy(parser);
	lexer_destroy(lexer);
	file_destroy(file);
	string_destroy(progPath);
	string_destroy(objPath);
	string_destroy(tmpString);
}
