#include "compiler/node.h"
#include "shic/debug/assert.h"
#include "shic/io/print.h"

Node *node_create(Allocator *allocator, NodeKind kind) {
	Node *node = allocator_alloc(allocator, sizeof(Node));
	*node = (Node){
		.allocator = allocator,
		.kind = kind,
	};

	switch (node->kind) {
		case (NODE_FN):
			dynlist_init(allocator, &node->fn.args);
			break ;

		case (NODE_BLOCK):
			dynlist_init(allocator, &node->block.nodes);
			break ;

		case (NODE_CALL):
			dynlist_init(allocator, &node->call.args);
			break ;

		default: 
			break ;
	}
	return node;
}

void node_dump(const Node *node) {
	static u8 index = 0;

	switch (node->kind) {
		case (NODE_FN):
			print("fn ");
			if (node->fn.isExtern)
				print("extern ");
			print("{}(", node->fn.name);
			dynlist_forEach(node->fn.args, it) {
				const Node *current = *it.elem;

				node_dump(current);
				if (it.idx + 1 < it.end)
					print(", ");
			}
			print("): {}",
				node->isMutable ? "mut " : "");
			node_dump(node->fn.returnType);
			print(" ");
			if (node->fn.block)
				node_dump(node->fn.block);
			break ;

		case (NODE_TYPENAME):
			print("typename {} : ", node->typename.name);
			node_dump(node->typename.definition);
			break ;

		case (NODE_ARG):
			print("{}{}: ", 
				node->isMutable ? "mut " : "", node->arg.name);
			node_dump(node->arg.type);
			break ;

		case (NODE_BLOCK):
			if (!dynlist_size(node->block.nodes)) {
				print("{}");
				break ;
			}

			print("{\n");
			index++;
			dynlist_forEach(node->block.nodes, it) {
				const Node *current = *it.elem;

				print("{t' '{}}", index * 4);
				node_dump(current);
				print("\n");
			}
			index--;
			print("{t' '{}}}", index * 4);
			break ;

		case (NODE_LET):
			print("let {}{}: ", 
				node->let.isMutable ? "mut " : "", node->let.name);
			node_dump(node->let.type);
			if (node->let.expr) {
				print(" = ");
				node_dump(node->let.expr);
			}
			break ;

		case (NODE_COND):
			print("if ");
			node_dump(node->cond.cond);
			print(" ");
			node_dump(node->cond.then);
			if (node->cond.or) {
				print("\n{t' '{}}else ", index * 4);
				node_dump(node->cond.or);
			}
			break ;

		case (NODE_LOOP):
			print("loop ");
			if (node->loop.cond) {
				node_dump(node->loop.cond);
				print(" ");
			}
			node_dump(node->loop.block);
			break ;

		case (NODE_BREAK):
			print("break");
			break ;

		case (NODE_CONTINUE):
			print("continue");
			break ;

		case (NODE_RETURN):
			print("return ");
			if (node->ret.value)
				node_dump(node->ret.value);
			break ;

		case (NODE_CALL):
			node_dump(node->call.caller);
			print("(");
			dynlist_forEach(node->call.args, it) {
				const Node *current = *it.elem;

				node_dump(current);
				if (it.idx + 1 != it.end)
					print(", ");
			}
			print(")");
			break ;

		case (NODE_BUILTIN):
			switch (node->callBuiltin.kind) {
				case (BUILTIN_ARRAY_SIZE):
					node_dump(node->callBuiltin.array);
					print(".size()");
					break ;

				case (BUILTIN_SLICE):
					print("slice(");
					node_dump(node->callBuiltin.slice.ptr);
					print(", ");
					node_dump(node->callBuiltin.slice.len);
					print(")");
					break ;

				case (BUILTIN_SIZEOF):
					print("sizeof(");
					node_dump(node->callBuiltin.sizeOf);
					print(")");
					break ;

				default:
					unreachable();
			}
			break ;

		case (NODE_BINARY):
			print("(");
			node_dump(node->binary.left);
			print(") {} (", token_kindSV(node->binary.op));
			node_dump(node->binary.right);
			print(")");
			break ;

		case (NODE_LUNARY):
			print("{}", token_kindSV(node->unary.op));
			node_dump(node->unary.expr);
			break ;

		case (NODE_RUNARY):
			node_dump(node->unary.expr);
			print("{}", token_kindSV(node->unary.op));
			break ;

		case (NODE_ACCESS):
			node_dump(node->access.from);
			switch (node->access.kind) {
				case (NODEACCESS_DYN_INDEX):
					print("[");
					node_dump(node->access.dynIndex);
					print("]");
					break ;

				case (NODEACCESS_NAME):
					print(".{}", node->access.name);
					break ;

				case (NODEACCESS_FIX_INDEX):
					print("[{}{}]", 
						node->access.fixIndex.fromEnd ? "valueSize - 1 - " : "",
						node->access.fixIndex.index);
					break ;

				default:
					unreachable();
			}
			break ;

		case (NODE_TYPE):
			if (node->solvedType) {
				type_dump(node->solvedType);
				break ;	
			}

			switch (node->type.kind) {
				case (NODETYPE_VOID):
					print("none");
					break ;

				case (NODETYPE_AUTO):
					print("auto");
					break ;
				
				case (NODETYPE_DIRECT):
					print("{}", node->type.directName);
					break ;

				case (NODETYPE_FN):
					print("fn({}", node->type.fn.retType->isMutable ? "mut " : "");
					node_dump(node->type.fn.retType);
					print(")(");
					dynlist_forEach(node->type.fn.args, it) {
						Node *current = *it.elem;

						if (current->isMutable)
							print("mut ");
						node_dump(current);
						if (it.idx + 1 < it.end)
							print(", ");
					}
					print(")");
					break ;
				
				case (NODETYPE_ARRAY):
				case (NODETYPE_ARRAY_RAW):
					node_dump(node->type.array.elemType);
					print("[{}]", node->type.kind == NODETYPE_ARRAY_RAW ? "*" : "");
					break ;

				case (NODETYPE_STRUCT):
					print("{}{ ", node->type.strct.isUnion ? "union " : "");
					dynlist_forEach(node->type.strct.members, it) {
						const NodeTypeStructMember *current = it.elem;

						print("{}: ", current->name);
						node_dump(current->type);
						if (it.idx + 1 != it.end)
							print(", ");
					}
					print(" }");
					break ;

				case (NODETYPE_TUPLE):
					print("(");
					dynlist_forEach(node->type.tuple.types, it) {
						node_dump(*it.elem);
						if (it.idx + 1 != it.end)
							print(", ");
					}
					print(")", index * 4);
					break ;

				case (NODETYPE_REF):
					node_dump(node->type.ref.type);
					print("&");
					break ;

				case (NODETYPE_ENUM):
					print("enum : ");
					node_dump(node->type.enm.membersType);
					print(" { ");
					dynlist_forEach(node->type.enm.members, it) {
						print("{} = ", it.elem->name);
						node_dump(it.elem->value);
						if (it.idx + 1 != it.end)
							print(", ");
					}
					print(" }");
					break ;

				default:
					unreachable();
			}
			break ;

		case (NODE_CAST):
			print("(");
			node_dump(node->cast.expr);
			print(" as ");
			if (node->solvedType)
				type_dump(node->solvedType);
			else
				node_dump(node->cast.type);
			print(")");
			break ;

		case (NODE_VAR):
			print("{}", node->var);
			break ;
			
		case (NODE_VALUE):
			NodeValue nodevalue = node->value;

			switch (nodevalue.kind) {
				case (NODEVALUE_DIRECT):
					if (nodevalue.direct.kind == ANY_CHAR)
						print("{}", (u8)nodevalue.direct.c);
					else
						print("{}", nodevalue.direct);
					break ;

				case (NODEVALUE_ARRAY):
					print("[");
					dynlist_forEach(nodevalue.array.values, it) {
						node_dump(*it.elem);
						if (it.idx + 1 < it.end)
							print(", ");
					}
					print("]");
					break ;

				case (NODEVALUE_STRUCT):
					print("{ ");
					dynlist_forEach(node->value.strct.values, it) {
						if (it.elem->memberName.len)
							print("{}: ", it.elem->memberName);
						else if (it.elem->isSpread)
							print("..");
						node_dump(it.elem->value);
						if (it.idx + 1 != it.end)
							print(", ");
					}
					print(" }");
					break ;

				case (NODEVALUE_TUPLE):
					print("(");
					dynlist_forEach(node->value.tuple.values, it) {
						node_dump(*it.elem);
						if (it.idx + 1 != it.end)
							print(", ");
					}
					print(")");
					break ;

				default:
					unreachable();
			}
			break ;

		case (NODE_REST):
			node_dump(node->rest.from);
			switch (node->rest.kind) {
				case (NODEREST_FIX_INDEX):
					print("[{}..{}]",
						node->rest.fixIndexs.before, 
						node->rest.fixIndexs.after);
					break ;

				case (NODEREST_DYN_INDEX):
					print("[");
					if (node->rest.dynIndex.start)
						node_dump(node->rest.dynIndex.start);
					print("..");
					if (node->rest.dynIndex.end)
						node_dump(node->rest.dynIndex.end);
					print("]");
					break ;

				default:
					unreachable();
			}
			break ;

		case (NODE_MATCH):
			print("match ");
			node_dump(node->match.matchValue);
			print(" {\n");
			++index;
			dynlist_forEach(node->match.branches, it) {
				NodeMatchBranch *branch = it.elem;

				print("{t' '{}}", index * 4);
				dynlist_forEach(branch->patterns, it) {
					NodeMatchPattern *pattern = it.elem;

					switch (pattern->kind) {
						case (NODEMATCH_EXPR):
							node_dump(pattern->expr);
							break ;

						case (NODEMATCH_RANGE):
							if (pattern->range.start)
								node_dump(pattern->range.start);
							print("..");
							if (pattern->range.end)
								node_dump(pattern->range.end);
							break ;

						case (NODEMATCH_WILDCARD):
							print("_");
							break ;

						default:
							unreachable();
					}
					if (it.idx + 1 != it.end)
						print(" | ");
				}
				print(" : ");
				node_dump(branch->value);
				print(",\n");
			}
			--index;
			print("{t' '{}}}", index * 4);
			break ;

		default:
			unreachable();
	}
}

void node_destroyInner(Node *node) {
	switch (node->kind) {
		case (NODE_FN):
			dynlist_forEach(node->fn.args, it)
				node_destroy(*it.elem);
			dynlist_destroy(node->fn.args);
			node_destroy(node->fn.returnType);
			node_destroy(node->fn.block);
			break ;

		case (NODE_TYPENAME):
			node_destroy(node->typename.definition);
			break ;

		case (NODE_ARG):
			node_destroy(node->arg.type);
			break ;

		case (NODE_BLOCK):
			dynlist_forEach(node->block.nodes, it)
				node_destroy(*it.elem);
			break ;

		case (NODE_LET):
			node_destroy(node->let.type);
			node_destroy(node->let.expr);
			break ;

		case (NODE_COND):
			node_destroy(node->cond.cond);
			node_destroy(node->cond.then);
			node_destroy(node->cond.or);
			break ;

		case (NODE_LOOP):
			node_destroy(node->loop.cond);
			node_destroy(node->loop.block);
			break ;

		case (NODE_RETURN):
			node_destroy(node->ret.value);
			break ;

		case (NODE_CALL):
			node_destroy(node->call.caller);
			dynlist_forEach(node->call.args, it)
				node_destroy(*it.elem);
			dynlist_destroy(node->call.args);
			break ;

		case (NODE_BUILTIN):
			switch (node->callBuiltin.kind) {
				case (BUILTIN_ARRAY_SIZE):
					node_destroy(node->callBuiltin.array);
					break ;

				case (BUILTIN_SLICE):
					node_destroy(node->callBuiltin.slice.ptr);
					node_destroy(node->callBuiltin.slice.len);
					break ;

				case (BUILTIN_SIZEOF):
					node_destroy(node->callBuiltin.sizeOf);
					break ;

				default:
					unreachable();
			}
			break ;

		case (NODE_BINARY):
			node_destroy(node->binary.left);
			node_destroy(node->binary.right);
			break ;

		case (NODE_LUNARY):
		case (NODE_RUNARY):
			node_destroy(node->unary.expr);
			break ;

		case (NODE_ACCESS):
			node_destroy(node->access.from);
			switch (node->access.kind) {
				case (NODEACCESS_DYN_INDEX):
					node_destroy(node->access.dynIndex);
					break ;

				default:
					break ;
			}
			break ;

		case (NODE_CAST):
			node_destroy(node->cast.expr);
			node_destroy(node->cast.type);
			break ;

		case (NODE_TYPE):
			NodeType nodetype = node->type;

			switch (nodetype.kind) {
				case (NODETYPE_FN):
					node_destroy(nodetype.fn.retType);
					dynlist_forEach(nodetype.fn.args, it)
						node_destroy(*it.elem);
					dynlist_destroy(nodetype.fn.args);
					break ;

				case (NODETYPE_ARRAY):
				case (NODETYPE_ARRAY_RAW):
					node_destroy(nodetype.array.elemType);
					break ;

				case (NODETYPE_STRUCT):
					dynlist_forEach(nodetype.strct.members, it)
						node_destroy(it.elem->type);
					dynlist_destroy(nodetype.strct.members);
					break ;

				case (NODETYPE_TUPLE):
					dynlist_forEach(nodetype.tuple.types, it)
						node_destroy(*it.elem);
					dynlist_destroy(nodetype.tuple.types);
					break ;

				case (NODETYPE_REF):
					node_destroy(nodetype.ref.type);
					break ;

				case (NODETYPE_ENUM):
					node_destroy(nodetype.enm.membersType);
					dynlist_forEach(nodetype.enm.members, it)
						node_destroy(it.elem->value);
					dynlist_destroy(nodetype.enm.members);
					break ;

				default:
					break ;
			}
			break ;

		case (NODE_VALUE):
			NodeValue nodevalue = node->value;

			switch (nodevalue.kind) {
				case (NODEVALUE_ARRAY):
					dynlist_forEach(nodevalue.array.values, it)
						node_destroy(*it.elem);
					dynlist_destroy(nodevalue.array.values);
					break ;

				case (NODEVALUE_STRUCT):
					dynlist_forEach(nodevalue.strct.values, it)
						node_destroy(it.elem->value);
					dynlist_destroy(nodevalue.strct.values);
					break ;

				case (NODEVALUE_TUPLE):
					dynlist_forEach(nodevalue.tuple.values, it)
						node_destroy(*it.elem);
					dynlist_destroy(nodevalue.tuple.values);
					break ;

				default:
					break ;
			}
			break ;

		case (NODE_REST):
			node_destroy(node->rest.from);
			switch (node->rest.kind) {
				default:
					break ;
			}
			break ;

		case (NODE_MATCH):
			node_destroy(node->match.matchValue);
			dynlist_forEach(node->match.branches, it) {
				NodeMatchBranch *branch = it.elem;

				dynlist_forEach(branch->patterns, it) {
					NodeMatchPattern *pattern = it.elem;

					switch (pattern->kind) {
						case (NODEMATCH_EXPR):
							node_destroy(pattern->expr);
							break ;

						case (NODEMATCH_RANGE):
							node_destroy(pattern->range.start);
							node_destroy(pattern->range.end);
							break ;

						default:
							break ;
					}
				}
				dynlist_destroy(branch->patterns);
			}
			dynlist_destroy(node->match.branches);
			break ;

		default:
			break ;
	}
}

void node_destroy(Node *node) {
	if (!node)
		return ;
	node_destroyInner(node);
	allocator_free(node->allocator, node);
}
