#include "compiler/general.h"
#include "shic/memory/mallocator.h"
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>

Allocator *g_allocator = allocator(&g_mallocator);

File *file;
Lexer *lexer;
Parser *parser;
Resolver *resolver;

void compiler_init() {
	LLVMInitializeAllTargetInfos();
	LLVMInitializeAllTargets();
	LLVMInitializeAllTargetMCs();
	LLVMInitializeAllAsmPrinters();
	LLVMInitializeAllAsmParsers();

	file = file_create(g_allocator, nullptr);
	lexer = lexer_create(g_allocator);
	parser = parser_create(g_allocator);
	resolver = resolver_create(g_allocator);
}

void compiler_end() {
	resolver_destroy(resolver);
	parser_destroy(parser);
	lexer_destroy(lexer);
	file_destroy(file);
}
