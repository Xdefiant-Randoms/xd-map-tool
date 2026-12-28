#include "zscript/compiler.hpp"
#include "zscript/runtime.hpp"
#include <iostream>
#include <algorithm>
#include <stdexcept>

namespace
{
	void require(bool condition, const char* message)
	{
		if (!condition)
		{
			throw std::runtime_error(message);
		}
	}

	zscript::compile_result compile(const std::string& source)
	{
		const zscript::source_file file{"test.zs", source};
		return zscript::compile(std::span(&file, 1));
	}
}

int main()
{
	try
	{
		const auto result = compile(R"(
		fn main() {
			level.round = 1;
			let worker = spawn rounds(2);
			let a = [1, 2, "three"];
			let b = {};
			b.name = "sample";
			if (a[0] == 1 && b.name != "") { emit(level, "ready", a); }
			else { wait(0); }
		}
		fn rounds(n) {
			cancel_on(level, "stop");
			while (level.round <= n) {
				wait(0.05);
				let args = await_event(level, "round_complete");
				level.round = level.round + 1;
			}
			return undefined;
		})");
		for (const auto& d : result.diagnostics)
		{
			std::cerr << d.location.line << ":" << d.message << "\n";
		}
		require(result.diagnostics.empty(), "valid script rejected");
		require(result.program.functions.size() == 2, "functions not compiled");
		const auto bytes = zscript::encode(result.program);
		zscript::module decoded;
		std::string error;
		require(zscript::decode(bytes, decoded, error), "encoded module rejected");
		require(zscript::encode(decoded) == bytes, "module roundtrip differs");
		for (size_t length = 0; length < bytes.size(); ++length)
		{
			require(!zscript::decode(std::span(bytes.data(), length), decoded, error), "truncated module accepted");
		}
		auto corrupt = bytes;
		corrupt.push_back(0);
		require(!zscript::decode(corrupt, decoded, error), "trailing byte accepted");
		for (const auto* source :
		     {"fn main(){ missing(); }", "fn main(){ let x=1; let x=2; }", "fn main(){ wait(); }", "fn main(){ x=1; }",
		      "fn main(){ let a=1.2.3; }", "fn main(){ let a=\"unterminated; }", "fn main(){ if(true){let a=1;} a=2; }",
		      "fn main(a){}", "fn main(){} fn main(){}", "fn main(){ spawn wait(1); }", "fn main(){let true=1;}",
		      "fn main(){let false=1;}", "fn main(){let undefined=1;}", "fn main(true){}", "fn true(){} fn main(){}"})
		{
			require(!compile(source).diagnostics.empty(), "invalid source accepted");
		}
		auto invalid = result.program;
		invalid.functions[0].code[0] = 0xffffffff;
		require(!zscript::verify(invalid).empty(), "unknown opcode accepted");
		invalid = result.program;
		invalid.functions[0].code = {static_cast<uint32_t>(zscript::opcode::jump), 1};
		invalid.functions[0].locations.resize(2);
		require(!zscript::verify(invalid).empty(), "branch into operand accepted");
		const zscript::source_file gsc{"sample.gsc", R"(
		main() { level.round = 1; thread worker(); level notify("start"); }
		worker() { level endon("stop"); n = 0; while(n < 2) { wait 0.1; n = n + 1; } level waittill("done"); }
		)"};
		const auto converted = zscript::convert_gsc(gsc);
		for (const auto& d : converted.diagnostics)
		{
			std::cerr << d.location.line << ":" << d.message << "\n";
		}
		require(converted.diagnostics.empty(), "supported GSC subset rejected");
		require(converted.converted_source.find("let n = undefined") != std::string::npos, "GSC locals not normalized");
		const zscript::source_file outputs{
		    "outputs.gsc", "main(){ __zscript_event_0=1; level waittill(\"death\", victim, attacker); }"};
		const auto unpacked = zscript::convert_gsc(outputs);
		require(unpacked.diagnostics.empty(), "waittill output parameters rejected");
		require(unpacked.converted_source.find("let victim = undefined") != std::string::npos &&
		            unpacked.converted_source.find("victim = __zscript_event_1[0]") != std::string::npos &&
		            unpacked.converted_source.find("attacker = __zscript_event_1[1]") != std::string::npos,
		        "waittill payload order or temporary collision protection lost");
		for (const auto* bad :
		     {"main(){ level waittill(\"death\", 1); }", "main(){ level waittill(\"death\", level.victim); }",
		      "main(){ level waittill(\"death\", true); }"})
		{
			const zscript::source_file unsupported{"bad.gsc", bad};
			require(!zscript::convert_gsc(unsupported).diagnostics.empty(), "invalid waittill output accepted");
		}
		const zscript::source_file event_source{"event.gsc", R"GSC(
main() { thread listener(); wait 0; level notify("death", 17, 23); }
listener() { level waittill("death", victim, attacker, absent);
    level.victim = victim; level.attacker = attacker; level.absent = absent; }
)GSC"};
		const auto event_program = zscript::convert_gsc(event_source);
		require(event_program.diagnostics.empty(), "event integration source rejected");
		zscript::native_registry bindings;
		zscript::runtime vm(bindings);
		std::string event_error;
		require(vm.start(event_program.program, 1, {}, &event_error), event_error.c_str());
		vm.advance(0);
		require(std::holds_alternative<std::monostate>(vm.get(vm.level(), std::string("victim"))),
		        "listener resumed before notification");
		vm.advance(20);
		vm.advance(40);
		require(zscript::number(vm.get(vm.level(), std::string("victim"))) == 17 &&
		            zscript::number(vm.get(vm.level(), std::string("attacker"))) == 23 &&
		            std::holds_alternative<std::monostate>(vm.get(vm.level(), std::string("absent"))) &&
		            vm.faults().empty(),
		        "waittill did not preserve payload values or missing output semantics");

		const zscript::source_file modules[] = {
		    {"maps/main.gsc", "#include maps\\utility; main(){ level.value = add(2); thread maps\\worker::run(); }"},
		    {"maps/utility.gsc", "add(n){return n+3;}"},
		    {"maps/worker.gsc", "run(){ level.worker=7; wait 0; level.finished=9; }"}};
		const auto linked = zscript::convert_gsc(modules, "maps/main.gsc");
		for (const auto& d : linked.diagnostics)
		{
			std::cerr << d.message << "\n";
		}
		require(linked.diagnostics.empty(), "include/namespace migration rejected");
		zscript::runtime module_vm;
		require(module_vm.start(linked.program, 2, {}, &event_error), event_error.c_str());
		module_vm.advance(0);
		require(zscript::number(module_vm.get(module_vm.level(), std::string("value"))) == 5 &&
		            zscript::number(module_vm.get(module_vm.level(), std::string("worker"))) == 7,
		        "included function or namespaced thread did not execute");
		module_vm.advance(20);
		require(zscript::number(module_vm.get(module_vm.level(), std::string("finished"))) == 9 &&
		            module_vm.faults().empty(),
		        "namespaced worker did not resume");
		require(!zscript::convert_gsc(modules[0]).diagnostics.empty(),
		        "single-file converter silently discarded includes");
		require(!zscript::convert_gsc(std::span(modules).first(1), "maps/main.gsc").diagnostics.empty(),
		        "missing include accepted");
		require(!zscript::convert_gsc(modules, "../maps/main.gsc").diagnostics.empty(), "module traversal accepted");
		const zscript::source_file ambiguous[] = {
		    {"main.gsc", "#include a; #include b; main(){ f(); }"}, {"a.gsc", "f(){}"}, {"b.gsc", "f(){}"}};
		require(!zscript::convert_gsc(ambiguous, "main.gsc").diagnostics.empty(), "ambiguous import accepted");
		const zscript::source_file cyclic[] = {{"a.gsc", "#include b; main(){ helper(); }"},
		                                       {"b.gsc", "#include a; helper(){ level.cycle=1; }"}};
		require(zscript::convert_gsc(cyclic, "a.gsc").diagnostics.empty(), "bounded include cycle rejected");
		const zscript::source_file unresolved[] = {{"main.gsc", "main(){ maps\\missing::run(); }"}};
		require(!zscript::convert_gsc(unresolved, "main.gsc").diagnostics.empty(), "unknown namespace accepted");
		const zscript::source_file engine[] = {{"main.gsc", R"GSC(main(){ GiveWeapon("zombie_thompson"); })GSC"}};
		require(!zscript::convert_gsc(engine, "main.gsc").diagnostics.empty(), "unknown WaW native accepted");
		const zscript::source_file entity_source{"entity.gsc", R"GSC(
main(){ player = test_player(); player thread worker(13); level.started=1; }
worker(n){ self.mark=n; self waittill("stop"); self.finished=1; }
)GSC"};
		const zscript::native_import entity_natives[] = {{"test_player", 1, 0}};
		const auto entity_program = zscript::convert_gsc(entity_source, entity_natives);
		require(entity_program.diagnostics.empty(), "entity-bound GSC thread rejected");
		const zscript::entity_ref actor{11, 1, 4, 8};
		zscript::native_registry entity_bindings;
		entity_bindings.bind(entity_natives[0], [&](auto&, auto, auto) -> zscript::value { return actor; });
		zscript::runtime entity_vm(entity_bindings);
		bool current_actor = true;
		entity_vm.set_entity_validator([&](auto entity) { return current_actor && entity == actor; });
		require(entity_vm.start(entity_program.program, 11, {}, &event_error), event_error.c_str());
		entity_vm.advance(0);
		require(zscript::number(entity_vm.get(actor, std::string("mark"))) == 13 &&
		            zscript::number(entity_vm.get(entity_vm.level(), std::string("started"))) == 1,
		        "entity receiver or child-before-parent startup changed");
		const auto before_cancel = entity_vm.tasks();
		const auto worker_task = std::find_if(before_cancel.begin(), before_cancel.end(),
		                                      [](const auto& task) { return task.function == "worker"; });
		require(worker_task != before_cancel.end(), "entity worker disappeared before cancellation");
		const auto owned_task = worker_task->reference;
		current_actor = false;
		entity_vm.advance(20);
		const auto entity_tasks = entity_vm.tasks();
		require(
		    std::any_of(entity_tasks.begin(), entity_tasks.end(), [&](const auto& task)
		                { return task.reference == owned_task && task.status == zscript::task_status::cancelled; }) &&
		        entity_vm.faults().empty(),
		    "stale entity-owned thread was not cancelled");
		const auto nonentity = compile("fn main(){ spawn_on(level, worker()); } fn worker(){wait(1);}");
		require(nonentity.diagnostics.empty(), "spawn_on source rejected");
		zscript::runtime invalid_receiver;
		require(invalid_receiver.start(nonentity.program, 12, {}, &event_error), event_error.c_str());
		invalid_receiver.advance(0);
		require(!invalid_receiver.faults().empty(), "nonentity task receiver accepted");
		require(!compile("fn main(){spawn_on(level, wait(1));}").diagnostics.empty(),
		        "entity spawn accepted native wait");
		std::string additive = "fn main(){ return 0";
		std::string postfix = "fn main(){ return level";
		for (unsigned i = 0; i < 10000; ++i)
		{
			additive += "+1";
			postfix += ".field";
		}
		additive += ";}";
		postfix += ";}";
		require(!compile(additive).diagnostics.empty(), "deep additive AST was not bounded");
		require(!compile(postfix).diagnostics.empty(), "deep postfix AST was not bounded");
		const auto minimum = compile("fn main(){ return -9223372036854775808; }");
		require(minimum.diagnostics.empty(), "minimum signed integer rejected");
		require(std::get<int64_t>(minimum.program.constants.front()) == INT64_MIN, "minimum signed integer changed");
		auto many_args = std::string("fn main(){emit(level,\"event\"");
		for (unsigned i = 0; i < 257; ++i)
		{
			many_args += ",1";
		}
		many_args += ");}";
		require(!compile(many_args).diagnostics.empty(), "event payload exceeded runtime limit");
		invalid = minimum.program;
		invalid.constants.front() = std::string(1024 * 1024 + 1, 'x');
		require(!zscript::verify(invalid).empty(), "oversized string constant accepted");
		invalid = minimum.program;
		invalid.constants.assign(17, std::string(1024 * 1024, 'x'));
		require(!zscript::verify(invalid).empty(), "oversized serialized module accepted");
		bool refused = false;
		try
		{
			zscript::encode(invalid);
		}
		catch (const std::exception&)
		{
			refused = true;
		}
		require(refused, "encoder allocated oversized module");
		const zscript::source_file long_name{std::string(1025, 'x'), "fn main(){}"};
		require(!zscript::compile(std::span(&long_name, 1)).diagnostics.empty(), "oversized source name accepted");
		std::cout << "zscript compiler/verifier tests passed\n";
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << e.what() << "\n";
		return 1;
	}
}
