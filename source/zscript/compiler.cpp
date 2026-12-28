#include "compiler.hpp"
#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <iomanip>
#include <stdexcept>

namespace zscript
{
	namespace
	{
		struct token
		{
			std::string text;
			source_location location;
			bool quoted = false;
		};

		struct failure : std::runtime_error
		{
			source_location location;
			failure(const token& at, const std::string& message);
		};

		failure::failure(const token& at, const std::string& message)
		    : std::runtime_error(message), location(at.location)
		{
		}

		std::vector<token> lex(const source_file& source)
		{
			std::vector<token> out;
			size_t at = 0;
			source_location position{source.name, 1, 1};
			auto take = [&]()
			{
				const char c = source.text[at++];
				if (c == '\n')
				{
					++position.line;
					position.column = 1;
				}
				else
				{
					++position.column;
				}
				return c;
			};
			while (at < source.text.size())
			{
				const char c = source.text[at];
				if (std::isspace(static_cast<unsigned char>(c)))
				{
					take();
					continue;
				}
				if (source.text.compare(at, 2, "//") == 0)
				{
					while (at < source.text.size() && take() != '\n')
					{
					}
					continue;
				}
				if (source.text.compare(at, 2, "/*") == 0)
				{
					const token start{"", position};
					take();
					take();
					while (at < source.text.size() && source.text.compare(at, 2, "*/") != 0)
					{
						take();
					}
					if (at == source.text.size())
					{
						throw failure(start, "unterminated comment");
					}
					take();
					take();
					continue;
				}
				token t{"", position};
				if (c == '"')
				{
					t.quoted = true;
					take();
					bool closed = false;
					while (at < source.text.size())
					{
						char x = take();
						if (x == '"')
						{
							closed = true;
							break;
						}
						if (x == '\\')
						{
							if (at == source.text.size())
							{
								break;
							}
							x = take();
							if (x == 'n')
							{
								x = '\n';
							}
							else if (x == 't')
							{
								x = '\t';
							}
							else if (x != '\\' && x != '"')
							{
								throw failure(t, "unsupported string escape");
							}
						}
						t.text += x;
					}
					if (!closed)
					{
						throw failure(t, "unterminated string");
					}
				}
				else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
				{
					while (at < source.text.size() &&
					       (std::isalnum(static_cast<unsigned char>(source.text[at])) || source.text[at] == '_'))
					{
						t.text += take();
					}
				}
				else if (std::isdigit(static_cast<unsigned char>(c)))
				{
					while (at < source.text.size() &&
					       (std::isdigit(static_cast<unsigned char>(source.text[at])) || source.text[at] == '.'))
					{
						t.text += take();
					}
				}
				else
				{
					t.text += take();
					if (at < source.text.size())
					{
						const auto pair = t.text + source.text[at];
						if (pair == "==" || pair == "!=" || pair == "<=" || pair == ">=" || pair == "&&" ||
						    pair == "||" || pair == "::")
						{
							t.text += take();
						}
					}
				}
				out.push_back(std::move(t));
				if (out.size() > 1000000)
				{
					throw failure(out.back(), "source token limit exceeded");
				}
			}
			out.push_back({"<eof>", position});
			return out;
		}

		struct expression
		{
			token at;
			std::string kind;
			std::vector<expression> children;
			uint32_t tree_depth = 1;
			expression() = default;
			expression(token origin, std::string form, std::vector<expression> operands);
			void check_depth();
		};

		expression::expression(token origin, std::string form, std::vector<expression> operands)
		    : at(std::move(origin)), kind(std::move(form)), children(std::move(operands))
		{
			check_depth();
		}

		void expression::check_depth()
		{
			tree_depth = 1;
			for (const auto& child : children)
			{
				tree_depth = std::max(tree_depth, child.tree_depth + 1);
			}
			if (tree_depth > 128)
			{
				throw failure(at, "expression tree depth limit exceeded");
			}
		}

		bool reserved_name(const std::string& name)
		{
			constexpr const char* reserved[] = {"false", "fn",    "if",       "let",  "level",     "return",
			                                    "self",  "spawn", "spawn_on", "true", "undefined", "while"};
			return std::ranges::find(reserved, name) != std::end(reserved);
		}

		struct statement
		{
			token at;
			std::string kind, name;
			expression value;
			std::vector<statement> body, otherwise;
		};

		struct function_ast
		{
			token name;
			std::vector<token> parameters;
			std::vector<statement> body;
		};

		struct binary_operator
		{
			const char* text;
			int precedence;
			opcode code;
		};

		constexpr binary_operator binary_operators[] = {
		    {"!=", 3, opcode::not_equal}, {"%", 6, opcode::modulo},  {"&&", 2, opcode::jump_false},
		    {"*", 6, opcode::multiply},   {"+", 5, opcode::add},     {"-", 5, opcode::subtract},
		    {"/", 6, opcode::divide},     {"<", 4, opcode::less},    {"<=", 4, opcode::less_equal},
		    {"==", 3, opcode::equal},     {">", 4, opcode::greater}, {">=", 4, opcode::greater_equal},
		    {"||", 1, opcode::jump_false}};

		const binary_operator* binary(const std::string& text)
		{
			const auto it = std::lower_bound(std::begin(binary_operators), std::end(binary_operators), text,
			                                 [](const auto& entry, const auto& key) { return entry.text < key; });
			return it != std::end(binary_operators) && it->text == text ? it : nullptr;
		}

		class parser
		{
			std::vector<token> tokens;
			size_t index = 0;
			unsigned depth = 0;
			bool gsc = false;
			const token& peek() const;
			token take();
			bool accept(const char* text);
			token expect(const char* text);
			token identifier();
			expression expr(int minimum = 0);
			expression atom();
			statement stmt();
			std::vector<statement> block();

		  public:
			explicit parser(const source_file& source, bool gsc_mode = false);
			std::vector<function_ast> parse();
			std::vector<token> includes;
		};

		parser::parser(const source_file& source, bool gsc_mode) : tokens(lex(source)), gsc(gsc_mode) {}

		const token& parser::peek() const
		{
			return tokens[index];
		}

		token parser::take()
		{
			const auto t = peek();
			if (index + 1 < tokens.size())
			{
				++index;
			}
			return t;
		}

		bool parser::accept(const char* text)
		{
			if (!peek().quoted && peek().text == text)
			{
				take();
				return true;
			}
			return false;
		}

		token parser::expect(const char* text)
		{
			const auto t = peek();
			if (!accept(text))
			{
				throw failure(t, std::string("expected '") + text + "'");
			}
			return t;
		}

		token parser::identifier()
		{
			const auto t = take();
			if (t.quoted || t.text.empty() ||
			    !(std::isalpha(static_cast<unsigned char>(t.text[0])) || t.text[0] == '_'))
			{
				throw failure(t, "expected identifier");
			}
			return t;
		}

		expression parser::atom()
		{
			const auto t = take();
			expression e{t, "name", {}};
			if (t.quoted || (!t.text.empty() && std::isdigit(static_cast<unsigned char>(t.text[0]))) ||
			    t.text == "true" || t.text == "false" || t.text == "undefined")
			{
				e.kind = "literal";
			}
			else if (t.text == "(" && !t.quoted)
			{
				e = expr();
				expect(")");
			}
			else if (t.text == "[" && !t.quoted)
			{
				e.kind = "array";
				if (!accept("]"))
				{
					do
					{
						e.children.push_back(expr());
					} while (accept(","));
					expect("]");
				}
			}
			else if (t.text == "{" && !t.quoted)
			{
				expect("}");
				e.kind = "struct";
			}
			else if (t.text == "-" || t.text == "!")
			{
				if (t.text == "-" && !peek().quoted && peek().text == "9223372036854775808")
				{
					e.at = take();
					e.at.text = "-9223372036854775808";
					e.kind = "literal";
				}
				else
				{
					e.kind = "unary";
					e.children.push_back(expr(7));
				}
			}
			else if (t.text == "spawn" || (gsc && t.text == "thread"))
			{
				e.kind = "spawn";
				e.children.push_back(expr(7));
			}
			else if (t.text.empty() || !(std::isalpha(static_cast<unsigned char>(t.text[0])) || t.text[0] == '_'))
			{
				throw failure(t, "expected expression");
			}
			if (gsc && e.kind == "name")
			{
				while (accept("\\"))
				{
					e.at.text += "\\" + identifier().text;
				}
				if (accept("::"))
				{
					e.at.text += "::" + identifier().text;
				}
			}
			while (true)
			{
				if (accept("."))
				{
					const auto field = identifier();
					expression key{field, "literal", {}};
					key.at.quoted = true;
					e = {field, "get", {std::move(e), std::move(key)}};
				}
				else if (accept("["))
				{
					auto key = expr();
					expect("]");
					e = {t, "get", {std::move(e), std::move(key)}};
				}
				else if (accept("("))
				{
					if (e.kind != "name")
					{
						throw failure(t, "only named calls are supported in v1");
					}
					e.kind = "call";
					if (!accept(")"))
					{
						do
						{
							e.children.push_back(expr());
						} while (accept(","));
						expect(")");
					}
				}
				else
				{
					break;
				}
			}
			e.check_depth();
			return e;
		}

		expression parser::expr(int minimum)
		{
			if (++depth > 128)
			{
				throw failure(peek(), "expression nesting limit exceeded");
			}
			auto left = atom();
			while (!peek().quoted)
			{
				const auto* op = binary(peek().text);
				if (!op || op->precedence < minimum)
				{
					break;
				}
				const auto t = take();
				left = {t, "binary", {std::move(left), expr(op->precedence + 1)}};
			}
			--depth;
			return left;
		}

		std::vector<statement> parser::block()
		{
			if (++depth > 128)
			{
				throw failure(peek(), "statement nesting limit exceeded");
			}
			expect("{");
			std::vector<statement> out;
			while (!accept("}"))
			{
				if (peek().text == "<eof>")
				{
					throw failure(peek(), "unterminated block");
				}
				out.push_back(stmt());
			}
			--depth;
			return out;
		}

		statement parser::stmt()
		{
			statement s;
			s.at = peek();
			s.kind = s.at.text;
			if (gsc && accept("wait"))
			{
				s.kind = "expr";
				s.value = {s.at, "call", {expr()}};
				expect(";");
			}
			else if (accept("let"))
			{
				s.name = identifier().text;
				expect("=");
				s.value = expr();
				expect(";");
			}
			else if (accept("return"))
			{
				if (accept(";"))
				{
					s.value = {{"undefined", s.at.location}, "literal", {}};
				}
				else
				{
					s.value = expr();
					expect(";");
				}
			}
			else if (accept("while") || accept("if"))
			{
				expect("(");
				s.value = expr();
				expect(")");
				s.body = block();
				if (s.kind == "if" && accept("else"))
				{
					s.otherwise = block();
				}
			}
			else
			{
				s.kind = "expr";
				s.value = expr();
				if (gsc && accept("thread"))
				{
					auto function = expr();
					if (function.kind != "call")
					{
						throw failure(function.at, "entity thread requires a named script call");
					}
					s.value = {{"spawn_on", s.at.location}, "call", {std::move(s.value), std::move(function)}};
				}
				if (gsc && (peek().text == "notify" || peek().text == "endon" || peek().text == "waittill"))
				{
					auto operation = take();
					expect("(");
					std::vector<expression> args{std::move(s.value), expr()};
					while (accept(","))
					{
						args.push_back(expr());
					}
					expect(")");
					if (operation.text == "waittill" && args.size() != 2)
					{
						for (size_t i = 2; i < args.size(); ++i)
						{
							if (args[i].kind != "name" || reserved_name(args[i].at.text))
							{
								throw failure(args[i].at, "waittill output must be a local variable name");
							}
						}
						s.kind = "waittill";
					}
					operation.text = operation.text == "notify"  ? "emit"
					                 : operation.text == "endon" ? "cancel_on"
					                                             : "await_event";
					s.value = {operation, "call", std::move(args)};
				}
				if (accept("="))
				{
					s.kind = "assign";
					s.value = {s.at, "assign", {std::move(s.value), expr()}};
				}
				expect(";");
			}
			return s;
		}

		std::vector<function_ast> parser::parse()
		{
			std::vector<function_ast> out;
			while (peek().text != "<eof>")
			{
				if (gsc && accept("#"))
				{
					expect("include");
					auto path = identifier();
					while (accept("\\"))
					{
						path.text += "\\" + identifier().text;
					}
					expect(";");
					includes.push_back(std::move(path));
					continue;
				}

				if (!gsc)
				{
					expect("fn");
				}
				else
				{
					accept("function");
				}
				function_ast f;
				f.name = identifier();
				expect("(");
				if (!accept(")"))
				{
					do
					{
						f.parameters.push_back(identifier());
					} while (accept(","));
					expect(")");
				}
				f.body = block();
				out.push_back(std::move(f));
			}
			return out;
		}

		class lowerer
		{
			module& output;
			function& target;
			std::map<std::string, uint32_t> locals;
			void expression_code(const expression& e);
			void call_code(const expression& e, bool spawn, bool receiver = false);
			void statement_code(const statement& s);
			void block_code(const std::vector<statement>& statements);
			uint32_t emit(opcode op, const token& at, std::initializer_list<uint32_t> operands = {});
			void literal(const token& at, constant value);

		  public:
			lowerer(module& m, function& f);
			void run(const function_ast& ast);
		};

		lowerer::lowerer(module& m, function& f) : output(m), target(f) {}

		uint32_t lowerer::emit(opcode op, const token& at, std::initializer_list<uint32_t> operands)
		{
			const auto pc = static_cast<uint32_t>(target.code.size());
			target.code.push_back(static_cast<uint32_t>(op));
			target.locations.push_back(at.location);
			for (const auto n : operands)
			{
				target.code.push_back(n);
				target.locations.push_back(at.location);
			}
			return pc;
		}

		void lowerer::literal(const token& at, constant value)
		{
			const auto i = static_cast<uint32_t>(output.constants.size());
			output.constants.push_back(std::move(value));
			emit(opcode::push, at, {i});
		}

		void lowerer::call_code(const expression& e, bool spawning, bool receiver)
		{
			const auto argc = static_cast<uint32_t>(e.children.size());
			for (const auto& child : e.children)
			{
				expression_code(child);
			}
			const auto f = std::find_if(output.functions.begin(), output.functions.end(),
			                            [&](const auto& f) { return f.name == e.at.text; });
			if (f != output.functions.end())
			{
				if (argc != f->parameters)
				{
					throw failure(e.at, "incorrect function argument count");
				}
				emit(receiver   ? opcode::spawn_on
				     : spawning ? opcode::spawn
				                : opcode::call,
				     e.at, {static_cast<uint32_t>(f - output.functions.begin()), argc});
				return;
			}
			if (spawning)
			{
				throw failure(e.at, "spawn requires a script function");
			}

			struct builtin
			{
				const char* name;
				opcode op;
				uint32_t arity;
			};

			constexpr builtin builtins[] = {{"await_event", opcode::await_event, 2},
			                                {"cancel_on", opcode::cancel_on, 2},
			                                {"emit", opcode::emit, 2},
			                                {"wait", opcode::wait, 1}};
			const auto b = std::find_if(std::begin(builtins), std::end(builtins),
			                            [&](const auto& b) { return e.at.text == b.name; });
			if (b != std::end(builtins))
			{
				if (argc < b->arity || (b->op != opcode::emit && argc != b->arity))
				{
					throw failure(e.at, "incorrect builtin argument count");
				}
				if (b->op == opcode::emit)
				{
					if (argc - 2 > 256)
					{
						throw failure(e.at, "event payload exceeds 256 values");
					}
					emit(b->op, e.at, {argc - 2});
				}
				else
				{
					emit(b->op, e.at);
				}
				return;
			}
			const auto n = std::find_if(output.natives.begin(), output.natives.end(),
			                            [&](const auto& n) { return n.name == e.at.text; });
			if (n == output.natives.end())
			{
				throw failure(e.at, "unknown function/native: " + e.at.text);
			}
			if (argc != n->arguments)
			{
				throw failure(e.at, "incorrect native argument count");
			}
			emit(opcode::native, e.at, {static_cast<uint32_t>(n - output.natives.begin()), argc});
		}

		void lowerer::expression_code(const expression& e)
		{
			if (e.kind == "literal")
			{
				if (e.at.quoted)
				{
					literal(e.at, e.at.text);
				}
				else if (e.at.text == "true" || e.at.text == "false")
				{
					literal(e.at, e.at.text == "true");
				}
				else if (e.at.text == "undefined")
				{
					literal(e.at, {});
				}
				else
				{
					size_t consumed = 0;
					try
					{
						if (e.at.text.find('.') != std::string::npos)
						{
							literal(e.at, std::stod(e.at.text, &consumed));
						}
						else
						{
							literal(e.at, static_cast<int64_t>(std::stoll(e.at.text, &consumed)));
						}
					}
					catch (const std::exception&)
					{
						throw failure(e.at, "invalid numeric literal");
					}
					if (consumed != e.at.text.size())
					{
						throw failure(e.at, "invalid numeric literal");
					}
				}
			}
			else if (e.kind == "name")
			{
				if (e.at.text == "level")
				{
					emit(opcode::level, e.at);
				}
				else if (e.at.text == "self")
				{
					emit(opcode::self, e.at);
				}
				else
				{
					const auto i = locals.find(e.at.text);
					if (i == locals.end())
					{
						throw failure(e.at, "unknown local: " + e.at.text);
					}
					emit(opcode::load, e.at, {i->second});
				}
			}
			else if (e.kind == "call" && e.at.text == "spawn_on")
			{
				if (e.children.size() != 2 || e.children[1].kind != "call")
				{
					throw failure(e.at, "spawn_on requires an entity and a named script call");
				}
				expression_code(e.children[0]);
				call_code(e.children[1], true, true);
			}
			else if (e.kind == "call")
			{
				call_code(e, false);
			}
			else if (e.kind == "spawn")
			{
				if (e.children[0].kind != "call")
				{
					throw failure(e.at, "spawn requires a function call");
				}
				call_code(e.children[0], true);
			}
			else if (e.kind == "array")
			{
				for (const auto& c : e.children)
				{
					expression_code(c);
				}
				emit(opcode::make_array, e.at, {static_cast<uint32_t>(e.children.size())});
			}
			else if (e.kind == "struct")
			{
				emit(opcode::make_struct, e.at);
			}
			else if (e.kind == "get")
			{
				expression_code(e.children[0]);
				expression_code(e.children[1]);
				emit(opcode::get, e.at);
			}
			else if (e.kind == "unary")
			{
				expression_code(e.children[0]);
				emit(e.at.text == "-" ? opcode::negate : opcode::logical_not, e.at);
			}
			else if (e.kind == "binary")
			{
				expression_code(e.children[0]);
				if (e.at.text == "&&" || e.at.text == "||")
				{
					emit(opcode::duplicate, e.at);
					if (e.at.text == "||")
					{
						emit(opcode::logical_not, e.at);
					}
					const auto branch = emit(opcode::jump_false, e.at, {0});
					emit(opcode::pop, e.at);
					expression_code(e.children[1]);
					target.code[branch + 1] = static_cast<uint32_t>(target.code.size());
				}
				else
				{
					expression_code(e.children[1]);
					emit(binary(e.at.text)->code, e.at);
				}
			}
			else
			{
				throw failure(e.at, "unsupported expression");
			}
		}

		void lowerer::block_code(const std::vector<statement>& statements)
		{
			const auto scope = locals;
			for (const auto& s : statements)
			{
				statement_code(s);
			}
			locals = scope;
		}

		void lowerer::statement_code(const statement& s)
		{
			if (s.kind == "let")
			{
				if (locals.contains(s.name) || reserved_name(s.name))
				{
					throw failure(s.at, "duplicate or reserved local");
				}
				expression_code(s.value);
				const auto slot = target.locals++;
				locals.emplace(s.name, slot);
				emit(opcode::store, s.at, {slot});
			}
			else if (s.kind == "assign")
			{
				const auto& left = s.value.children[0];
				const auto& right = s.value.children[1];
				if (left.kind == "get")
				{
					expression_code(left.children[0]);
					expression_code(left.children[1]);
					expression_code(right);
					emit(opcode::set, s.at);
					emit(opcode::pop, s.at);
				}
				else if (left.kind == "name" && locals.contains(left.at.text))
				{
					expression_code(right);
					emit(opcode::store, s.at, {locals.at(left.at.text)});
				}
				else
				{
					throw failure(s.at, "assignment requires a declared local or field");
				}
			}
			else if (s.kind == "if" || s.kind == "while")
			{
				const auto start = static_cast<uint32_t>(target.code.size());
				expression_code(s.value);
				const auto test = emit(opcode::jump_false, s.at, {0});
				block_code(s.body);
				const auto jump = emit(opcode::jump, s.at, {start});
				target.code[test + 1] = static_cast<uint32_t>(target.code.size());
				if (s.kind == "if")
				{
					block_code(s.otherwise);
					target.code[jump + 1] = static_cast<uint32_t>(target.code.size());
				}
			}
			else
			{
				expression_code(s.value);
				emit(s.kind == "return" ? opcode::return_value : opcode::pop, s.at);
			}
		}

		void lowerer::run(const function_ast& ast)
		{
			for (const auto& p : ast.parameters)
			{
				if (!locals.emplace(p.text, static_cast<uint32_t>(locals.size())).second || reserved_name(p.text))
				{
					throw failure(p, "duplicate or reserved parameter");
				}
			}
			target.locals = target.parameters;
			block_code(ast.body);
			literal(ast.name, {});
			emit(opcode::return_value, ast.name);
		}

		std::string print_expression(const expression& e)
		{
			if (e.kind == "literal" && e.at.quoted)
			{
				std::string out = "\"";
				for (char c : e.at.text)
				{
					if (c == '\n')
					{
						out += "\\n";
					}
					else if (c == '\t')
					{
						out += "\\t";
					}
					else
					{
						if (c == '\\' || c == '\"')
						{
							out += '\\';
						}
						out += c;
					}
				}
				return out + '\"';
			}
			if (e.kind == "literal" || e.kind == "name")
			{
				return e.at.text;
			}
			if (e.kind == "get")
			{
				return print_expression(e.children[0]) + "[" + print_expression(e.children[1]) + "]";
			}
			if (e.kind == "binary")
			{
				return "(" + print_expression(e.children[0]) + " " + e.at.text + " " + print_expression(e.children[1]) +
				       ")";
			}
			if (e.kind == "unary")
			{
				return "(" + e.at.text + print_expression(e.children[0]) + ")";
			}
			if (e.kind == "spawn")
			{
				return "spawn " + print_expression(e.children[0]);
			}
			if (e.kind == "struct")
			{
				return "{}";
			}
			std::string out = e.kind == "call" ? e.at.text + "(" : "[";
			for (size_t i = 0; i < e.children.size(); ++i)
			{
				if (i)
				{
					out += ", ";
				}
				out += print_expression(e.children[i]);
			}
			return out + (e.kind == "call" ? ")" : "]");
		}

		void collect_locals(const std::vector<statement>& statements, std::set<std::string>& names)
		{
			for (const auto& s : statements)
			{
				if (s.kind == "assign" && s.value.children[0].kind == "name")
				{
					names.insert(s.value.children[0].at.text);
				}
				if (s.kind == "waittill")
				{
					for (size_t i = 2; i < s.value.children.size(); ++i)
					{
						names.insert(s.value.children[i].at.text);
					}
				}
				collect_locals(s.body, names);
				collect_locals(s.otherwise, names);
			}
		}

		void print_statements(std::ostringstream& out, const std::vector<statement>& statements,
		                      const std::string& indent, std::string_view original, size_t& temporary)
		{
			for (const auto& s : statements)
			{
				out << indent;
				if (s.kind == "while" || s.kind == "if")
				{
					out << s.kind << " (" << print_expression(s.value) << ") {\n";
					print_statements(out, s.body, indent + "    ", original, temporary);
					out << indent << "}";
					if (!s.otherwise.empty())
					{
						out << " else {\n";
						print_statements(out, s.otherwise, indent + "    ", original, temporary);
						out << indent << "}";
					}
					out << "\n";
				}
				else if (s.kind == "waittill")
				{
					std::string name;
					do
					{
						name = "__zscript_event_" + std::to_string(temporary++);
					} while (original.find(name) != std::string_view::npos);
					out << "let " << name << " = await_event(" << print_expression(s.value.children[0]) << ", "
					    << print_expression(s.value.children[1]) << ");\n";
					for (size_t i = 2; i < s.value.children.size(); ++i)
					{
						out << indent << s.value.children[i].at.text << " = " << name << "[" << i - 2 << "];\n";
					}
				}
				else if (s.kind == "assign")
				{
					out << print_expression(s.value.children[0]) << " = " << print_expression(s.value.children[1])
					    << ";\n";
				}
				else
				{
					if (s.kind == "return")
					{
						out << "return ";
					}
					if (s.kind == "let")
					{
						out << "let " << s.name << " = ";
					}
					out << print_expression(s.value) << ";\n";
				}
			}
		}
	}

	compile_result compile(std::span<const source_file> sources, std::span<const native_import> natives,
	                       std::string_view entry)
	{
		compile_result result;
		try
		{
			std::vector<function_ast> ast;
			size_t total_bytes = 0;
			if (sources.size() > 4096 || natives.size() > 4096)
			{
				throw failure({}, "source/native count limit exceeded");
			}
			for (const auto& source : sources)
			{
				if (source.name.size() > 1024)
				{
					throw failure({}, "source name exceeds 1024 bytes");
				}
				total_bytes += source.text.size();
				if (total_bytes > 16 * 1024 * 1024)
				{
					throw failure({"", {source.name}}, "combined sources exceed 16 MiB");
				}
				if (source.text.size() > 4 * 1024 * 1024)
				{
					throw failure({"", {source.name}}, "source exceeds 4 MiB");
				}
				auto functions = parser(source).parse();
				for (auto& f : functions)
				{
					if (reserved_name(f.name.text))
					{
						throw failure(f.name, "reserved function name");
					}
					if (ast.size() >= 4096)
					{
						throw failure(f.name, "function count limit exceeded");
					}
					ast.push_back(std::move(f));
				}
			}
			result.program.natives.assign(natives.begin(), natives.end());
			for (const auto& f : ast)
			{
				result.program.functions.push_back({f.name.text, static_cast<uint32_t>(f.parameters.size())});
			}
			const auto it = std::find_if(ast.begin(), ast.end(), [&](const auto& f) { return f.name.text == entry; });
			if (it == ast.end())
			{
				throw failure({}, "entry function not found: " + std::string(entry));
			}
			result.program.entry = static_cast<uint32_t>(it - ast.begin());
			for (size_t i = 0; i < ast.size(); ++i)
			{
				lowerer(result.program, result.program.functions[i]).run(ast[i]);
			}
			result.diagnostics = verify(result.program);
		}
		catch (const failure& e)
		{
			result.diagnostics.push_back({e.location, e.what()});
		}
		catch (const std::exception& e)
		{
			result.diagnostics.push_back({{}, e.what()});
		}
		if (!result.diagnostics.empty())
		{
			result.program = {};
		}
		return result;
	}

	compile_result convert_gsc(const source_file& source, std::span<const native_import> natives)
	{
		compile_result result;
		try
		{
			if (source.text.size() > 4 * 1024 * 1024)
			{
				throw failure({"", {source.name}}, "source exceeds 4 MiB");
			}
			if (source.name.size() > 1024)
			{
				throw failure({}, "source name exceeds 1024 bytes");
			}
			parser parsed(source, true);
			const auto ast = parsed.parse();
			if (!parsed.includes.empty())
			{
				throw failure(parsed.includes.front(), "GSC includes require the multi-source converter");
			}
			std::ostringstream out;
			out << "// Converted supported GSC source subset. Review native bindings and self ownership.\n";
			for (const auto& f : ast)
			{
				out << "fn " << f.name.text << "(";
				std::set<std::string> locals;
				collect_locals(f.body, locals);
				for (size_t i = 0; i < f.parameters.size(); ++i)
				{
					if (i)
					{
						out << ", ";
					}
					out << f.parameters[i].text;
					locals.erase(f.parameters[i].text);
				}
				out << ") {\n";
				for (const auto& name : locals)
				{
					out << "    let " << name << " = undefined;\n";
				}
				size_t temporary = 0;
				print_statements(out, f.body, "    ", source.text, temporary);
				out << "}\n\n";
			}
			const source_file converted{source.name + ".zs", out.str()};
			result = compile(std::span(&converted, 1), natives);
			result.converted_source = converted.text;
		}
		catch (const failure& e)
		{
			result.diagnostics.push_back({e.location, e.what()});
		}
		catch (const std::exception& e)
		{
			result.diagnostics.push_back({{source.name}, e.what()});
		}
		return result;
	}

	compile_result convert_gsc(std::span<const source_file> sources, std::string_view entry_source,
	                           std::span<const native_import> natives, std::string_view entry)
	{
		compile_result result;
		try
		{
			const auto module_name = [](std::string path)
			{
				std::replace(path.begin(), path.end(), '\\', '/');
				if (path.ends_with(".gsc"))
				{
					path.resize(path.size() - 4);
				}
				if (path.empty() || path.size() > 1024 || path.front() == '/' || path.back() == '/' ||
				    path.find("//") != std::string::npos ||
				    !std::all_of(path.begin(), path.end(),
				                 [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '/'; }))
				{
					throw failure({}, "invalid GSC module path");
				}
				return path;
			};

			struct unit
			{
				const source_file* source = nullptr;
				std::vector<function_ast> functions;
				std::vector<token> includes;
				std::map<std::string, std::string> names;
			};

			std::vector<unit> units;
			std::map<std::string, size_t> modules;
			size_t total = 0;
			if (sources.empty() || sources.size() > 128)
			{
				throw failure({}, "GSC migration requires 1..128 source modules");
			}
			for (const auto& source : sources)
			{
				total += source.text.size();
				if (source.text.size() > 4 * 1024 * 1024 || total > 16 * 1024 * 1024)
				{
					throw failure({"", {source.name}}, "GSC source size limit exceeded");
				}
				if (!modules.emplace(module_name(source.name), units.size()).second)
				{
					throw failure({"", {source.name}}, "duplicate GSC module path");
				}
				parser parsed(source, true);
				unit item;
				item.source = &source;
				item.functions = parsed.parse();
				item.includes = std::move(parsed.includes);
				for (const auto& f : item.functions)
				{
					if (reserved_name(f.name.text) ||
					    !item.names.emplace(f.name.text, "__gsc_" + std::to_string(units.size()) + "_" + f.name.text)
					         .second)
					{
						throw failure(f.name, "duplicate or reserved GSC function name");
					}
				}
				units.push_back(std::move(item));
			}
			const auto entry_module = modules.find(module_name(std::string(entry_source)));
			if (entry_module == modules.end() || !units[entry_module->second].names.contains(std::string(entry)))
			{
				throw failure({}, "GSC entry module/function not found");
			}
			std::vector<source_file> converted;
			for (size_t index = 0; index < units.size(); ++index)
			{
				auto& current = units[index];
				std::set<size_t> imported;
				std::function<void(size_t)> visit = [&](size_t parent)
				{
					for (const auto& include : units[parent].includes)
					{
						const auto found = modules.find(module_name(include.text));
						if (found == modules.end())
						{
							throw failure(include, "unresolved GSC include: " + include.text);
						}
						if (imported.insert(found->second).second)
						{
							visit(found->second);
						}
					}
				};
				visit(index);
				std::function<void(expression&)> resolve = [&](expression& e)
				{
					if (e.kind == "call")
					{
						const auto separator = e.at.text.find("::");
						if (separator != std::string::npos)
						{
							const auto found = modules.find(module_name(e.at.text.substr(0, separator)));
							const auto name = e.at.text.substr(separator + 2);
							if (found == modules.end() || !units[found->second].names.contains(name))
							{
								throw failure(e.at, "unresolved GSC namespace call: " + e.at.text);
							}
							e.at.text = units[found->second].names.at(name);
						}
						else if (current.names.contains(e.at.text))
						{
							e.at.text = current.names.at(e.at.text);
						}
						else
						{
							std::string selected;
							for (const auto target : imported)
							{
								if (const auto found = units[target].names.find(e.at.text);
								    found != units[target].names.end())
								{
									if (!selected.empty())
									{
										throw failure(e.at, "ambiguous included GSC function: " + e.at.text);
									}
									selected = found->second;
								}
							}
							if (!selected.empty())
							{
								e.at.text = std::move(selected);
							}
						}
					}
					for (auto& child : e.children)
					{
						resolve(child);
					}
				};
				std::function<void(std::vector<statement>&)> resolve_body = [&](auto& body)
				{
					for (auto& statement : body)
					{
						resolve(statement.value);
						resolve_body(statement.body);
						resolve_body(statement.otherwise);
					}
				};
				std::ostringstream out;
				for (auto& f : current.functions)
				{
					resolve_body(f.body);
					out << "fn " << current.names.at(f.name.text) << "(";
					std::set<std::string> locals;
					collect_locals(f.body, locals);
					for (size_t n = 0; n < f.parameters.size(); ++n)
					{
						if (n)
						{
							out << ", ";
						}
						out << f.parameters[n].text;
						locals.erase(f.parameters[n].text);
					}
					out << ") {\n";
					for (const auto& local : locals)
					{
						out << "    let " << local << " = undefined;\n";
					}
					size_t temporary = 0;
					print_statements(out, f.body, "    ", current.source->text, temporary);
					out << "}\n\n";
				}
				converted.push_back({current.source->name + ".zs", out.str()});
			}
			converted.push_back({"__gsc_entry.zs", "fn " + std::string(entry) + "(){ return " +
			                                           units[entry_module->second].names.at(std::string(entry)) +
			                                           "(); }\n"});
			result = compile(converted, natives, entry);
			for (const auto& source : converted)
			{
				result.converted_source += "// Module: " + source.name + "\n" + source.text;
			}
		}
		catch (const failure& e)
		{
			result.diagnostics.push_back({e.location, e.what()});
		}
		catch (const std::exception& e)
		{
			result.diagnostics.push_back({{}, e.what()});
		}
		return result;
	}
}
