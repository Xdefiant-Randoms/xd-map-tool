#include "../zscript/runtime.hpp"
#include <iostream>
#include <stdexcept>

namespace
{
	using namespace zscript;

	void require(bool ok, const char* message)
	{
		if (!ok)
		{
			throw std::runtime_error(message);
		}
	}

	struct fixture
	{
		zscript::module program;
		std::vector<value> records;
		native_registry bindings;
		fixture();
		uint32_t constant(zscript::constant item);
		uint32_t fn(std::string name, std::vector<uint32_t> code, uint32_t locals = 0);
		runtime create(runtime_limits limits = {});
	};

	fixture::fixture()
	{
		program.natives.push_back({"record", 1, 1});
		bindings.bind(program.natives.front(),
		              [this](runtime&, std::span<const value> args, entity_ref)
		              {
			              records.push_back(args.front());
			              return value{};
		              });
	}

	uint32_t fixture::constant(zscript::constant item)
	{
		program.constants.push_back(std::move(item));
		return static_cast<uint32_t>(program.constants.size() - 1);
	}

	uint32_t fixture::fn(std::string name, std::vector<uint32_t> code, uint32_t locals)
	{
		function f;
		f.name = std::move(name);
		f.locals = locals;
		f.code = std::move(code);
		f.locations.resize(f.code.size(), {"runtime-test.zs", 7, 3});
		program.functions.push_back(std::move(f));
		return static_cast<uint32_t>(program.functions.size() - 1);
	}

	runtime fixture::create(runtime_limits limits)
	{
		runtime r(bindings, limits);
		std::string error;
		require(r.start(program, 1, {}, &error), error.c_str());
		return r;
	}

	constexpr uint32_t op(opcode code)
	{
		return static_cast<uint32_t>(code);
	}

	void timers_and_nested_calls()
	{
		fixture f;
		const auto delay = f.constant(0.05), zero = f.constant(int64_t(0));
		const auto one = f.constant(int64_t(1)), two = f.constant(int64_t(2)), none = f.constant({});
		f.fn("main", {op(opcode::call), 1, 0, op(opcode::pop), op(opcode::push), two, op(opcode::native), 0, 1,
		              op(opcode::pop), op(opcode::push), none, op(opcode::return_value)});
		f.fn("nested", {op(opcode::push), delay, op(opcode::wait), op(opcode::pop), op(opcode::push), one,
		                op(opcode::native), 0, 1, op(opcode::pop), op(opcode::push), zero, op(opcode::wait),
		                op(opcode::pop), op(opcode::push), none, op(opcode::return_value)});
		auto r = f.create();
		r.advance(100);
		require(f.records.empty(), "wait resumed immediately");
		r.advance(149);
		require(f.records.empty(), "wait resumed before deadline");
		r.advance(150);
		require(f.records == std::vector<value>{int64_t(1)}, "timed wait lost nested frame");
		r.advance(150);
		require(f.records == std::vector<value>{int64_t(1), int64_t(2)}, "wait(0) did not resume next update");
		require(r.faults().empty(), "timer script faulted");
	}

	void broadcast_and_spawn_order()
	{
		fixture f;
		const auto name = f.constant(std::string("go")), payload = f.constant(int64_t(42));
		const auto none = f.constant({}), index = f.constant(int64_t(0));
		f.fn("main", {op(opcode::spawn), 1, 0, op(opcode::pop), op(opcode::spawn), 1, 0, op(opcode::pop),
		              op(opcode::level), op(opcode::push), name, op(opcode::push), payload, op(opcode::emit), 1,
		              op(opcode::pop), op(opcode::push), none, op(opcode::return_value)});
		f.fn("listener", {op(opcode::level), op(opcode::push), name, op(opcode::await_event), op(opcode::push), index,
		                  op(opcode::get), op(opcode::native), 0, 1, op(opcode::pop), op(opcode::push), none,
		                  op(opcode::return_value)});
		auto r = f.create();
		r.advance(0);
		require(f.records == std::vector<value>{int64_t(42), int64_t(42)},
		        "notify was not a broadcast or spawn did not run child first");
		require(r.faults().empty(), "broadcast script faulted");
		f.records.clear();
		runtime_limits limited;
		limited.instructions_per_update = 1;
		limited.runaway_updates = 100;
		auto interrupted = f.create(limited);
		for (unsigned update = 0; update < 40; ++update)
		{
			interrupted.advance(update);
		}
		require(f.records == std::vector<value>{int64_t(42), int64_t(42)},
		        "budget exhaustion resumed spawn parent before child subscription");
	}

	void broadcast_outputs_are_independent()
	{
		fixture f;
		const auto event = f.constant(std::string("go")), original = f.constant(int64_t(42));
		const auto changed = f.constant(int64_t(99)), index = f.constant(int64_t(0)), none = f.constant({});
		f.fn("main", {op(opcode::spawn), 1, 0, op(opcode::pop), op(opcode::spawn), 2, 0, op(opcode::pop),
		              op(opcode::level), op(opcode::push), event, op(opcode::push), original, op(opcode::emit), 1,
		              op(opcode::pop), op(opcode::push), none, op(opcode::return_value)});
		f.fn("mutator",
		     {op(opcode::level),
		      op(opcode::push),
		      event,
		      op(opcode::await_event),
		      op(opcode::store),
		      0,
		      op(opcode::load),
		      0,
		      op(opcode::push),
		      index,
		      op(opcode::push),
		      changed,
		      op(opcode::set),
		      op(opcode::pop),
		      op(opcode::load),
		      0,
		      op(opcode::push),
		      index,
		      op(opcode::get),
		      op(opcode::native),
		      0,
		      1,
		      op(opcode::pop),
		      op(opcode::push),
		      none,
		      op(opcode::return_value)},
		     1);
		f.fn("observer", {op(opcode::level), op(opcode::push), event, op(opcode::await_event), op(opcode::push), index,
		                  op(opcode::get), op(opcode::native), 0, 1, op(opcode::pop), op(opcode::push), none,
		                  op(opcode::return_value)});
		auto r = f.create();
		r.advance(0);
		require(f.records == std::vector<value>{int64_t(99), int64_t(42)},
		        "one broadcast waiter modified another waiter's positional outputs");
	}

	void notification_snapshot_and_no_replay()
	{
		fixture f;
		const auto event = f.constant(std::string("go")), none = f.constant({}), one = f.constant(int64_t(1));
		f.fn("main", {op(opcode::level),
		              op(opcode::push),
		              event,
		              op(opcode::await_event),
		              op(opcode::pop),
		              op(opcode::push),
		              one,
		              op(opcode::native),
		              0,
		              1,
		              op(opcode::pop),
		              op(opcode::level),
		              op(opcode::push),
		              event,
		              op(opcode::await_event),
		              op(opcode::pop),
		              op(opcode::push),
		              one,
		              op(opcode::native),
		              0,
		              1,
		              op(opcode::pop),
		              op(opcode::push),
		              none,
		              op(opcode::return_value)});
		auto r = f.create();
		require(r.enqueue(r.level(), "go"), "valid pre-subscription event rejected");
		r.advance(0);
		require(f.records.empty(), "notification replayed to a later subscriber");
		r.enqueue(r.level(), "go");
		r.enqueue(r.level(), "go");
		r.advance(1);
		require(f.records.size() == 1, "recipient snapshot resumed a subsequent await");
		r.enqueue(r.level(), "go");
		r.advance(2);
		require(f.records.size() == 2, "second subscription did not receive new event");
	}

	void cancellation_precedes_await()
	{
		fixture f;
		const auto event = f.constant(std::string("stop")), none = f.constant({});
		f.fn("main",
		     {op(opcode::level), op(opcode::push), event, op(opcode::cancel_on), op(opcode::pop), op(opcode::level),
		      op(opcode::push), event, op(opcode::await_event), op(opcode::pop), op(opcode::push), none,
		      op(opcode::native), 0, 1, op(opcode::pop), op(opcode::push), none, op(opcode::return_value)});
		auto r = f.create();
		r.advance(0);
		r.enqueue(r.level(), "stop");
		r.advance(1);
		require(f.records.empty(), "cancelled task resumed its await");
		require(r.tasks().front().status == task_status::cancelled, "cancel_on did not cancel task");
	}

	void entity_identity_and_restart()
	{
		fixture f;
		const auto event = f.constant(std::string("stop"));
		f.fn("main", {op(opcode::self), op(opcode::push), event, op(opcode::await_event), op(opcode::return_value)});
		runtime r(f.bindings);
		entity_ref old{1, 2, 10, 1}, fresh{1, 2, 10, 2};
		r.set_entity_validator([&](entity_ref ref) { return ref == old || ref == fresh; });
		require(r.start(f.program, 1, old), "entity-owned script failed start");
		r.set(old, std::string("points"), int64_t(100));
		require(std::holds_alternative<std::monostate>(r.get(fresh, std::string("points"))),
		        "reused entity slot inherited stale fields");
		r.advance(0);
		r.cancel_entity(old);
		require(r.tasks().front().status == task_status::cancelled, "entity lifetime did not cancel owned task");
		const auto old_level = r.level();
		require(r.start(f.program, 2, entity_ref{2, 2, 10, 1}), "restart failed");
		require(!r.enqueue(old_level, "stop"), "old epoch object accepted after restart");
		require(!r.enqueue(old, "stop"), "old epoch entity accepted after restart");
		require(!r.start(f.program, 2), "reused session epoch accepted");
	}

	void limits_and_faults()
	{
		fixture f;
		f.fn("main", {op(opcode::jump), 0});
		runtime_limits limits;
		limits.instructions_per_update = 5;
		limits.runaway_updates = 2;
		auto r = f.create(limits);
		r.advance(0);
		require(r.faults().empty(), "budget exhaustion faulted before configured threshold");
		r.advance(1);
		require(r.faults().size() == 1 && r.faults().front().location.line == 7,
		        "runaway task was not diagnosed at source location");
		fixture native;
		const auto none = native.constant({});
		native.fn("main", {op(opcode::push), none, op(opcode::return_value)});
		runtime unbound;
		std::string error;
		require(!unbound.start(native.program, 1, {}, &error) && error.find("record") != std::string::npos,
		        "unbound native module linked successfully");
		fixture math;
		const auto one = math.constant(int64_t(1)), zero = math.constant(int64_t(0));
		math.fn("main", {op(opcode::push), one, op(opcode::push), zero, op(opcode::divide), op(opcode::return_value)});
		auto failed = math.create();
		failed.advance(0);
		require(failed.faults().size() == 1, "division by zero did not trap");
	}

	void object_cycles_and_heap_limit()
	{
		fixture f;
		const auto none = f.constant({}), delay = f.constant(int64_t(1));
		f.fn("main", {op(opcode::push), delay, op(opcode::wait), op(opcode::pop), op(opcode::push), none,
		              op(opcode::return_value)});
		auto r = f.create();
		const auto object = r.make_struct();
		r.set(object, std::string("self"), object);
		r.set(r.level(), std::string("cycle"), object);
		r.advance(0);
		require(r.get(object, std::string("self")) == object, "cycle was not retained by tracing collector");
		r.set(r.level(), std::string("cycle"), value{});
		r.advance(1);
		bool stale = false;
		try
		{
			r.get(object, std::string("self"));
		}
		catch (const std::exception&)
		{
			stale = true;
		}
		require(stale, "unreachable cycle survived garbage collection");
		runtime_limits tiny;
		tiny.heap_bytes = 256;
		auto limited = f.create(tiny);
		bool exhausted = false;
		try
		{
			limited.set(limited.level(), std::string("text"), std::string(1024, 'x'));
		}
		catch (const std::exception&)
		{
			exhausted = true;
		}
		require(exhausted, "heap limit allowed oversized field allocation");
	}

	void array_and_stale_handle_values()
	{
		fixture f;
		const auto none = f.constant({});
		f.fn("main", {op(opcode::push), none, op(opcode::return_value)});
		auto r = f.create();
		const std::vector<value> values{int64_t(10), int64_t(20)};
		const auto array = r.make_array(values);
		r.set(array, std::string("label"), std::string("group"));
		require(r.get(array, std::string("size")) == value{int64_t(2)}, "array size included string keys");
		require(r.array_values(array) == values, "array values were not in integer key order");
		r.set(array, int64_t(0), int64_t(30));
		require(r.get(array, std::string("length")) == value{int64_t(2)}, "array replacement changed length");
		r.set(array, int64_t(-5), int64_t(40));
		require(r.get(array, std::string("size")) == value{int64_t(3)}, "array insertion did not update length");
		bool read_only = false;
		try
		{
			r.set(array, std::string("length"), int64_t(99));
		}
		catch (const std::exception&)
		{
			read_only = true;
		}
		require(read_only, "array length was writable");
		entity_ref retired{1, 2, 9, 1};
		r.set_entity_validator([](entity_ref) { return false; });
		r.set(r.level(), std::string("old_actor"), retired);
		require(r.get(r.level(), std::string("old_actor")) == value{retired}, "stale handle was not an inert value");
		require(!r.valid(retired) && !r.enqueue(retired, "event"), "stale handle accepted for engine operation");
		bool dereference = false;
		try
		{
			r.get(retired, std::string("points"));
		}
		catch (const std::exception&)
		{
			dereference = true;
		}
		require(dereference, "stale handle dereference did not trap");
	}

	void child_cancellation_is_independent()
	{
		fixture f;
		const auto event = f.constant(std::string("stop")), delay = f.constant(0.01);
		const auto none = f.constant({}), one = f.constant(int64_t(1));
		f.fn("main", {op(opcode::level), op(opcode::push), event, op(opcode::cancel_on), op(opcode::pop),
		              op(opcode::spawn), 1, 0, op(opcode::pop), op(opcode::level), op(opcode::push), event,
		              op(opcode::await_event), op(opcode::return_value)});
		f.fn("child", {op(opcode::push), delay, op(opcode::wait), op(opcode::pop), op(opcode::push), one,
		               op(opcode::native), 0, 1, op(opcode::pop), op(opcode::push), none, op(opcode::return_value)});
		auto r = f.create();
		r.advance(0);
		r.enqueue(r.level(), "stop");
		r.advance(10);
		require(f.records == std::vector<value>{int64_t(1)}, "child inherited its parent's cancellation subscriptions");
	}

	void local_and_stack_memory_is_bounded()
	{
		fixture f;
		const auto text = f.constant(std::string(1024, 'x'));
		f.fn("main", {op(opcode::push), text, op(opcode::return_value)});
		runtime_limits tiny;
		tiny.heap_bytes = 256;
		auto r = f.create(tiny);
		r.advance(0);
		require(r.faults().size() == 1, "operand strings escaped heap accounting");
		fixture locals;
		const auto none = locals.constant({});
		locals.fn("main", {op(opcode::push), none, op(opcode::return_value)}, 64);
		runtime bounded(locals.bindings, tiny);
		require(!bounded.start(locals.program, 1), "call-frame locals escaped heap accounting");
	}

	void wake_fault_is_contained()
	{
		fixture f;
		const auto delay = f.constant(0.001), none = f.constant({});
		f.fn("main", {op(opcode::push), delay, op(opcode::wait), op(opcode::pop), op(opcode::push), none,
		              op(opcode::return_value)});
		runtime_limits tiny;
		tiny.heap_bytes = 256;
		auto r = f.create(tiny);
		r.advance(0);
		for (unsigned size = 0; size < 256; ++size)
		{
			try
			{
				r.set(r.level(), std::string("padding"), std::string(size, 'x'));
			}
			catch (const std::exception&)
			{
				break;
			}
		}
		r.advance(1);
		require(r.faults().size() == 1 && r.tasks().front().status == task_status::faulted,
		        "timer wake budget failure escaped the task boundary");
	}

	void spawn_runaway_and_fairness()
	{
		fixture looping;
		const auto none = looping.constant({});
		looping.fn("main", {op(opcode::spawn), 1, 0, op(opcode::pop), op(opcode::jump), 0});
		looping.fn("child", {op(opcode::push), none, op(opcode::return_value)});
		runtime_limits limits;
		limits.instructions_per_update = 8;
		limits.runaway_updates = 3;
		auto failed = looping.create(limits);
		for (unsigned i = 0; i < 3; ++i)
		{
			failed.advance(i);
		}
		require(!failed.faults().empty(), "spawning loop bypassed runaway detection");
		fixture fair;
		const auto zero = fair.constant(int64_t(0)), one = fair.constant(int64_t(1)), nil = fair.constant({});
		fair.fn("main", {op(opcode::spawn), 1, 0, op(opcode::pop), op(opcode::spawn), 2, 0, op(opcode::pop),
		                 op(opcode::push), nil, op(opcode::return_value)});
		fair.fn("worker", {op(opcode::push), zero, op(opcode::wait), op(opcode::pop), op(opcode::push), one,
		                   op(opcode::native), 0, 1, op(opcode::pop), op(opcode::push), nil, op(opcode::return_value)});
		fair.fn("spawning_chain",
		        {op(opcode::spawn), 2, 0, op(opcode::pop), op(opcode::push), nil, op(opcode::return_value)});
		limits.instructions_per_update = 1;
		limits.runaway_updates = 100;
		auto r = fair.create(limits);
		for (unsigned i = 0; i < 20; ++i)
		{
			r.advance(i);
		}
		require(fair.records == std::vector<value>{int64_t(1)}, "spawn chain starved an older runnable task");
	}

	void unknown_native_failure_is_contained()
	{
		fixture f;
		const auto none = f.constant({});
		f.fn("main", {op(opcode::push), none, op(opcode::native), 0, 1, op(opcode::return_value)});
		native_registry registry;
		registry.bind(f.program.natives.front(),
		              [](runtime&, std::span<const value>, entity_ref) -> value { throw 7; });
		runtime r(registry);
		require(r.start(f.program, 1), "failure containment fixture did not start");
		r.advance(0);
		require(!r.running() && !r.faults().empty(), "unknown native failure unwound the host update");
	}
}

int main()
{
	try
	{
		timers_and_nested_calls();
		broadcast_and_spawn_order();
		broadcast_outputs_are_independent();
		notification_snapshot_and_no_replay();
		cancellation_precedes_await();
		entity_identity_and_restart();
		limits_and_faults();
		object_cycles_and_heap_limit();
		array_and_stale_handle_values();
		child_cancellation_is_independent();
		local_and_stack_memory_is_bounded();
		wake_fault_is_contained();
		spawn_runaway_and_fairness();
		unknown_native_failure_is_contained();
		std::cout << "zscript runtime: 14 scenarios passed\n";
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
