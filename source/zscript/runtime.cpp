#include "runtime.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace zscript
{
	namespace
	{
		template <class... T> struct visitor : T...
		{
			using T::operator()...;
		};
		template <class... T> visitor(T...) -> visitor<T...>;

		bool numeric(const value& v)
		{
			return std::holds_alternative<int64_t>(v) || std::holds_alternative<double>(v);
		}

		field_key key_of(const value& v)
		{
			if (const auto p = std::get_if<int64_t>(&v))
			{
				return *p;
			}
			if (const auto p = std::get_if<std::string>(&v))
			{
				return *p;
			}
			throw std::runtime_error("field key must be an integer or string");
		}

		size_t value_bytes(const value& v)
		{
			const auto s = std::get_if<std::string>(&v);
			return sizeof(value) + (s ? s->size() : 0);
		}

		int integer_double_order(int64_t integer, double floating)
		{
			constexpr double upper = 9223372036854775808.0;
			if (floating >= upper)
			{
				return -1;
			}
			if (floating < -upper)
			{
				return 1;
			}
			const auto whole = static_cast<int64_t>(floating);
			if (integer != whole)
			{
				return integer < whole ? -1 : 1;
			}
			double ignored;
			const auto fraction = std::modf(floating, &ignored);
			return fraction > 0 ? -1 : (fraction < 0 ? 1 : 0);
		}

		int numeric_order(const value& a, const value& b)
		{
			if (const auto integer = std::get_if<int64_t>(&a); integer && std::holds_alternative<double>(b))
			{
				return integer_double_order(*integer, std::get<double>(b));
			}
			if (const auto integer = std::get_if<int64_t>(&b); integer && std::holds_alternative<double>(a))
			{
				return -integer_double_order(*integer, std::get<double>(a));
			}
			const auto x = number(a), y = number(b);
			return x < y ? -1 : (x > y ? 1 : 0);
		}

		bool same(const value& a, const value& b)
		{
			if (numeric(a) && numeric(b))
			{
				if (a.index() == b.index())
				{
					return a == b;
				}
				return numeric_order(a, b) == 0;
			}
			return a == b;
		}

		value finite(double n)
		{
			if (!std::isfinite(n))
			{
				throw std::runtime_error("non-finite arithmetic result");
			}
			return n;
		}

		value sum(const value& a, const value& b)
		{
			if (const auto s = std::get_if<std::string>(&a))
			{
				const auto other = std::get_if<std::string>(&b);
				if (!other)
				{
					throw std::runtime_error("string addition requires two strings");
				}
				if (s->size() + other->size() > 1024 * 1024)
				{
					throw std::runtime_error("string too large");
				}
				return *s + *other;
			}
			if (const auto x = std::get_if<int64_t>(&a))
			{
				if (const auto y = std::get_if<int64_t>(&b))
				{
					if ((*y > 0 && *x > INT64_MAX - *y) || (*y < 0 && *x < INT64_MIN - *y))
					{
						throw std::runtime_error("integer addition overflow");
					}
					return *x + *y;
				}
			}
			return finite(number(a) + number(b));
		}

		value difference(const value& a, const value& b)
		{
			if (const auto x = std::get_if<int64_t>(&a))
			{
				if (const auto y = std::get_if<int64_t>(&b))
				{
					if ((*y > 0 && *x < INT64_MIN + *y) || (*y < 0 && *x > INT64_MAX + *y))
					{
						throw std::runtime_error("integer subtraction overflow");
					}
					return *x - *y;
				}
			}
			return finite(number(a) - number(b));
		}

		value product(const value& a, const value& b)
		{
			if (const auto x = std::get_if<int64_t>(&a))
			{
				if (const auto y = std::get_if<int64_t>(&b))
				{
					if (*x != 0 && *y != 0)
					{
						if ((*x == -1 && *y == INT64_MIN) || (*y == -1 && *x == INT64_MIN))
						{
							throw std::runtime_error("integer multiplication overflow");
						}
						const bool overflow = *x > 0 ? (*y > 0 ? *x > INT64_MAX / *y : *y < INT64_MIN / *x)
						                             : (*y > 0 ? *x < INT64_MIN / *y : *x < INT64_MAX / *y);
						if (overflow)
						{
							throw std::runtime_error("integer multiplication overflow");
						}
					}
					return *x * *y;
				}
			}
			return finite(number(a) * number(b));
		}

		value quotient(const value& a, const value& b)
		{
			const auto denominator = number(b);
			if (denominator == 0)
			{
				throw std::runtime_error("division by zero");
			}
			return finite(number(a) / denominator);
		}

		value remainder(const value& a, const value& b)
		{
			const auto x = std::get_if<int64_t>(&a), y = std::get_if<int64_t>(&b);
			if (!x || !y || *y == 0)
			{
				throw std::runtime_error("modulo requires integers and nonzero divisor");
			}
			return (*x == INT64_MIN && *y == -1) ? int64_t(0) : *x % *y;
		}
	}

	bool truthy(const value& v)
	{
		return std::visit(visitor{[](std::monostate) { return false; }, [](bool n) { return n; },
		                          [](int64_t n) { return n != 0; }, [](double n) { return n != 0; },
		                          [](const std::string& s) { return !s.empty(); }, [](const auto&) { return true; }},
		                  v);
	}

	double number(const value& v)
	{
		if (const auto p = std::get_if<int64_t>(&v))
		{
			return static_cast<double>(*p);
		}
		if (const auto p = std::get_if<double>(&v))
		{
			return *p;
		}
		throw std::runtime_error("numeric operand required");
	}

	std::string display(const value& v)
	{
		return std::visit(visitor{[](std::monostate) { return std::string("undefined"); },
		                          [](bool n) { return std::string(n ? "true" : "false"); }, [](int64_t n)
		                          { return std::to_string(n); }, [](double n) { return std::to_string(n); },
		                          [](const std::string& s) { return s; }, [](entity_ref r)
		                          { return "entity:" + std::to_string(r.id) + ":" + std::to_string(r.generation); },
		                          [](task_ref r) { return "task:" + std::to_string(r.id); },
		                          [](object_ref r) { return "object:" + std::to_string(r.id); }},
		                  v);
	}

	void native_registry::bind(native_import signature, native_callback callback)
	{
		if (signature.name.empty() || signature.version != 1 || signature.arguments > 256 || !callback)
		{
			throw std::runtime_error("invalid native binding");
		}
		if (std::ranges::any_of(bindings_, [&](const binding& b) { return b.signature.name == signature.name; }))
		{
			throw std::runtime_error("duplicate native binding: " + signature.name);
		}
		bindings_.push_back({std::move(signature), std::move(callback)});
	}

	native_callback native_registry::find(const native_import& signature) const
	{
		const auto it = std::ranges::find_if(bindings_,
		                                     [&](const binding& b)
		                                     {
			                                     return b.signature.name == signature.name &&
			                                            b.signature.version == signature.version &&
			                                            b.signature.arguments == signature.arguments;
		                                     });
		return it == bindings_.end() ? native_callback{} : it->callback;
	}

	struct runtime::implementation
	{
		struct frame
		{
			uint32_t function = 0, pc = 0;
			size_t stack_base = 0;
			std::vector<value> locals;
		};

		struct subscription
		{
			value target;
			std::string name;
		};

		struct task
		{
			task_ref reference;
			entity_ref self;
			task_status status = task_status::runnable;
			std::vector<frame> frames;
			std::vector<value> stack;
			std::vector<subscription> cancellations;
			subscription waiting;
			uint64_t deadline = 0, update = 0, subscription_id = 0;
			uint64_t last_ran_update = 0, executed_update = 0, suspended_update = 0, bootstrap_parent = 0,
			         bootstrap_child = 0;
			uint32_t exhausted_updates = 0;
			source_location location;
		};

		struct object
		{
			bool array = false;
			std::map<field_key, value> fields;
			uint64_t integer_fields = 0;
		};

		struct queued_event
		{
			std::vector<uint64_t> cancel;
			std::vector<std::pair<uint64_t, uint64_t>> resume;
			std::vector<value> payload;
		};

		using handler = bool (*)(implementation&, task&);
		runtime* owner = nullptr;
		native_registry registry;
		runtime_limits limits;
		zscript::module program;
		std::vector<native_callback> bindings;
		uint64_t epoch = 0, next_task = 1, next_object = 1, now = 0, update = 0;
		uint32_t active_tasks = 0;
		bool started = false, advancing = false;
		object_ref level;
		std::map<uint64_t, object> objects;
		std::map<entity_ref, object_ref> entity_objects;
		std::map<uint64_t, task> tasks;
		std::deque<uint64_t> ready;
		std::deque<queued_event> events;
		std::vector<runtime_fault> faults;
		std::function<bool(entity_ref)> validator;
		size_t heap_used = 0;
		uint32_t operand(task& t);
		value pop(task& t);
		std::vector<value> arguments(task& t, uint32_t count);
		void push(task& t, value v);
		uint64_t create_task(uint32_t function, std::vector<value> arguments, entity_ref self);
		void call(task& t, uint32_t function, std::vector<value> arguments);
		object_ref create_object(bool array);
		object& resolve(const value& v);
		const object& resolve(const value& v) const;
		void validate_value(const value& v) const;
		void charge(size_t bytes);
		void collect();
		void process_events();
		void fault(task& t, std::string_view message) noexcept;
		void fault_session(std::string_view message) noexcept;
		void wake_parent(task& t);
		void update_tasks();
		void schedule();
		bool active(const task& t) const;
		bool valid_target(const value& v) const;
		void run(uint64_t id, uint32_t& budget);
		void cancel(task& t);
		static bool op_push(implementation&, task&);
		static bool op_load(implementation&, task&);
		static bool op_store(implementation&, task&);
		static bool op_level(implementation&, task&);
		static bool op_self(implementation&, task&);
		static bool op_get(implementation&, task&);
		static bool op_set(implementation&, task&);
		static bool op_array(implementation&, task&);
		static bool op_struct(implementation&, task&);
		static bool op_pop(implementation&, task&);
		static bool op_duplicate(implementation&, task&);
		template <value (*Operation)(const value&, const value&)> static bool binary(implementation&, task&);
		template <class Compare> static bool compare(implementation&, task&);
		static bool op_equal(implementation&, task&);
		static bool op_not_equal(implementation&, task&);
		static bool op_negate(implementation&, task&);
		static bool op_not(implementation&, task&);
		static bool op_jump(implementation&, task&);
		static bool op_jump_false(implementation&, task&);
		static bool op_call(implementation&, task&);
		static bool op_spawn(implementation&, task&);
		static bool op_spawn_on(implementation&, task&);
		static bool op_native(implementation&, task&);
		static bool op_return(implementation&, task&);
		static bool op_wait(implementation&, task&);
		static bool op_await(implementation&, task&);
		static bool op_emit(implementation&, task&);
		static bool op_cancel_on(implementation&, task&);
		static const std::array<handler, static_cast<size_t>(opcode::count)> handlers;
	};

	uint32_t runtime::implementation::operand(task& t)
	{
		auto& f = t.frames.back();
		return program.functions[f.function].code.at(f.pc++);
	}

	value runtime::implementation::pop(task& t)
	{
		if (t.stack.empty())
		{
			throw std::runtime_error("operand stack underflow");
		}
		value v = std::move(t.stack.back());
		t.stack.pop_back();
		heap_used -= value_bytes(v);
		return v;
	}

	std::vector<value> runtime::implementation::arguments(task& t, uint32_t count)
	{
		if (t.stack.size() < count)
		{
			throw std::runtime_error("argument stack underflow");
		}
		std::vector<value> out(count);
		for (uint32_t i = count; i > 0; --i)
		{
			out[i - 1] = pop(t);
		}
		return out;
	}

	void runtime::implementation::push(task& t, value v)
	{
		validate_value(v);
		if (t.stack.size() >= 4096)
		{
			throw std::runtime_error("operand stack limit exceeded");
		}
		charge(value_bytes(v));
		t.stack.push_back(std::move(v));
	}

	bool runtime::implementation::active(const task& t) const
	{
		return t.status == task_status::runnable || t.status == task_status::sleeping ||
		       t.status == task_status::awaiting;
	}

	void runtime::implementation::call(task& t, uint32_t fn, std::vector<value> args)
	{
		if (t.frames.size() >= limits.call_frames)
		{
			throw std::runtime_error("call-frame limit exceeded");
		}
		const auto& definition = program.functions.at(fn);
		frame f{fn, 0, t.stack.size(), std::vector<value>(definition.locals)};
		std::move(args.begin(), args.end(), f.locals.begin());
		size_t bytes = 0;
		for (const auto& local : f.locals)
		{
			bytes += value_bytes(local);
		}
		charge(bytes);
		t.frames.push_back(std::move(f));
	}

	uint64_t runtime::implementation::create_task(uint32_t fn, std::vector<value> args, entity_ref self)
	{
		if (active_tasks >= limits.tasks)
		{
			throw std::runtime_error("task limit exceeded");
		}
		const auto id = next_task++;
		if (tasks.size() >= size_t(limits.tasks) * 2)
		{
			const auto old = std::ranges::find_if(tasks, [&](const auto& entry) { return !active(entry.second); });
			if (old != tasks.end())
			{
				tasks.erase(old);
			}
		}
		task t;
		t.reference = {epoch, id};
		t.self = self;
		t.last_ran_update = update;
		call(t, fn, std::move(args));
		tasks.emplace(id, std::move(t));
		++active_tasks;
		return id;
	}

	void runtime::implementation::charge(size_t bytes)
	{
		if (bytes > limits.heap_bytes || heap_used > limits.heap_bytes - bytes)
		{
			throw std::runtime_error("heap budget exceeded");
		}
		heap_used += bytes;
	}

	object_ref runtime::implementation::create_object(bool array)
	{
		charge(sizeof(object));
		const auto id = next_object++;
		objects.emplace(id, object{array, {}});
		return {epoch, id};
	}

	void runtime::implementation::validate_value(const value& v) const
	{
		if (const auto p = std::get_if<double>(&v); p && !std::isfinite(*p))
		{
			throw std::runtime_error("non-finite value");
		}
		if (const auto p = std::get_if<std::string>(&v); p && p->size() > 1024 * 1024)
		{
			throw std::runtime_error("string too large");
		}
		if (const auto p = std::get_if<object_ref>(&v); p && (p->epoch != epoch || !objects.contains(p->id)))
		{
			throw std::runtime_error("stale object reference");
		}
		if (const auto p = std::get_if<task_ref>(&v); p && p->epoch != epoch)
		{
			throw std::runtime_error("stale task reference");
		}
		if (const auto p = std::get_if<entity_ref>(&v); p && p->epoch != epoch)
		{
			throw std::runtime_error("stale entity reference");
		}
	}

	runtime::implementation::object& runtime::implementation::resolve(const value& v)
	{
		validate_value(v);
		if (const auto p = std::get_if<entity_ref>(&v))
		{
			if (!owner->valid(*p))
			{
				throw std::runtime_error("stale entity reference");
			}
			const auto found = entity_objects.find(*p);
			if (found != entity_objects.end())
			{
				return objects.at(found->second.id);
			}
			const auto r = create_object(false);
			entity_objects.emplace(*p, r);
			return objects.at(r.id);
		}
		if (const auto p = std::get_if<object_ref>(&v))
		{
			return objects.at(p->id);
		}
		throw std::runtime_error("object or entity required");
	}

	const runtime::implementation::object& runtime::implementation::resolve(const value& v) const
	{
		return const_cast<implementation*>(this)->resolve(v);
	}

	bool runtime::implementation::valid_target(const value& v) const
	{
		if (!std::holds_alternative<object_ref>(v) && !std::holds_alternative<entity_ref>(v))
		{
			return false;
		}
		if (const auto reference = std::get_if<entity_ref>(&v); reference && !owner->valid(*reference))
		{
			return false;
		}
		try
		{
			validate_value(v);
			return true;
		}
		catch (const std::exception&)
		{
			return false;
		}
	}

	void runtime::implementation::cancel(task& t)
	{
		if (!active(t))
		{
			return;
		}
		--active_tasks;
		for (const auto& item : t.stack)
		{
			heap_used -= value_bytes(item);
		}
		for (const auto& f : t.frames)
		{
			for (const auto& local : f.locals)
			{
				heap_used -= value_bytes(local);
			}
		}
		for (const auto& sub : t.cancellations)
		{
			heap_used -= value_bytes(sub.target) + sub.name.size();
		}
		if (t.status == task_status::awaiting)
		{
			heap_used -= value_bytes(t.waiting.target) + t.waiting.name.size();
		}
		t.status = task_status::cancelled;
		t.frames.clear();
		t.stack.clear();
		t.cancellations.clear();
		t.waiting = {};
		wake_parent(t);
	}

	void runtime::implementation::wake_parent(task& t)
	{
		const auto parent = tasks.find(t.bootstrap_parent);
		if (parent == tasks.end() || !active(parent->second) || parent->second.bootstrap_child != t.reference.id)
		{
			return;
		}
		parent->second.bootstrap_child = 0;
		t.bootstrap_parent = 0;
		ready.push_front(parent->first);
	}

	void runtime::implementation::fault(task& t, std::string_view message) noexcept
	{
		try
		{
			if (faults.size() >= 512)
			{
				faults.erase(faults.begin());
			}
			faults.push_back({t.reference, t.location, std::string(message)});
			cancel(t);
		}
		catch (...)
		{
			started = false;
		}
		t.status = task_status::faulted;
	}

	void runtime::implementation::fault_session(std::string_view message) noexcept
	{
		try
		{
			faults.push_back({{epoch, 0}, {}, std::string(message)});
		}
		catch (...)
		{
		}
		for (auto& [id, t] : tasks)
		{
			if (!active(t))
			{
				continue;
			}
			try
			{
				cancel(t);
			}
			catch (...)
			{
			}
			t.status = task_status::faulted;
		}
		ready.clear();
		events.clear();
		started = false;
	}

	void runtime::implementation::process_events()
	{
		while (!events.empty())
		{
			auto e = std::move(events.front());
			events.pop_front();
			for (const auto& item : e.payload)
			{
				heap_used -= value_bytes(item);
			}
			for (const auto id : e.cancel)
			{
				const auto it = tasks.find(id);
				if (it != tasks.end() && active(it->second))
				{
					cancel(it->second);
				}
			}
			for (const auto [id, subscription_id] : e.resume)
			{
				const auto it = tasks.find(id);
				if (it == tasks.end() || it->second.status != task_status::awaiting ||
				    it->second.subscription_id != subscription_id)
				{
					continue;
				}
				try
				{
					const auto payload = owner->make_array(e.payload);
					auto& t = it->second;
					heap_used -= value_bytes(t.waiting.target) + t.waiting.name.size();
					t.waiting = {};
					t.status = task_status::runnable;
					push(t, payload);
					ready.push_back(id);
				}
				catch (const std::exception& error)
				{
					fault(it->second, error.what());
				}
			}
		}
	}

	void runtime::implementation::collect()
	{
		std::set<uint64_t> marked;
		std::vector<value> pending{level};
		for (auto it = entity_objects.begin(); it != entity_objects.end();)
		{
			if (!owner->valid(it->first))
			{
				it = entity_objects.erase(it);
			}
			else
			{
				pending.emplace_back(it->second);
				++it;
			}
		}
		for (auto it = tasks.begin(); it != tasks.end();)
		{
			if (!active(it->second))
			{
				++it;
				continue;
			}
			const auto& t = it->second;
			pending.insert(pending.end(), t.stack.begin(), t.stack.end());
			for (const auto& f : t.frames)
			{
				pending.insert(pending.end(), f.locals.begin(), f.locals.end());
			}
			pending.push_back(t.waiting.target);
			for (const auto& s : t.cancellations)
			{
				pending.push_back(s.target);
			}
			++it;
		}
		for (auto it = tasks.begin(); tasks.size() > limits.tasks && it != tasks.end();)
		{
			if (!active(it->second))
			{
				it = tasks.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (const auto& e : events)
		{
			pending.insert(pending.end(), e.payload.begin(), e.payload.end());
		}
		while (!pending.empty())
		{
			const auto v = std::move(pending.back());
			pending.pop_back();
			const auto ref = std::get_if<object_ref>(&v);
			if (!ref || ref->epoch != epoch || !objects.contains(ref->id) || !marked.insert(ref->id).second)
			{
				continue;
			}
			for (const auto& [key, item] : objects.at(ref->id).fields)
			{
				pending.push_back(item);
			}
		}
		heap_used = 0;
		for (auto it = objects.begin(); it != objects.end();)
		{
			if (!marked.contains(it->first))
			{
				it = objects.erase(it);
				continue;
			}
			heap_used += sizeof(object);
			for (const auto& [key, v] : it->second.fields)
			{
				heap_used += sizeof(field_key) + value_bytes(v) + 64;
				if (const auto text = std::get_if<std::string>(&key))
				{
					heap_used += text->size();
				}
			}
			++it;
		}
		for (const auto& [id, t] : tasks)
		{
			for (const auto& item : t.stack)
			{
				heap_used += value_bytes(item);
			}
			for (const auto& f : t.frames)
			{
				for (const auto& local : f.locals)
				{
					heap_used += value_bytes(local);
				}
			}
			for (const auto& sub : t.cancellations)
			{
				heap_used += value_bytes(sub.target) + sub.name.size();
			}
			if (t.status == task_status::awaiting)
			{
				heap_used += value_bytes(t.waiting.target) + t.waiting.name.size();
			}
		}
		for (const auto& event : events)
		{
			for (const auto& item : event.payload)
			{
				heap_used += value_bytes(item);
			}
		}
	}

	bool runtime::implementation::op_push(implementation& s, task& t)
	{
		const auto& c = s.program.constants.at(s.operand(t));
		std::visit([&](const auto& v) { s.push(t, v); }, c);
		return false;
	}

	bool runtime::implementation::op_load(implementation& s, task& t)
	{
		s.push(t, t.frames.back().locals.at(s.operand(t)));
		return false;
	}

	bool runtime::implementation::op_store(implementation& s, task& t)
	{
		const auto index = s.operand(t);
		auto item = s.pop(t);
		auto& local = t.frames.back().locals.at(index);
		const auto before = value_bytes(local), after = value_bytes(item);
		if (after > before)
		{
			s.charge(after - before);
		}
		else
		{
			s.heap_used -= before - after;
		}
		local = std::move(item);
		return false;
	}

	bool runtime::implementation::op_level(implementation& s, task& t)
	{
		s.push(t, s.level);
		return false;
	}

	bool runtime::implementation::op_self(implementation& s, task& t)
	{
		s.push(t, t.self);
		return false;
	}

	bool runtime::implementation::op_get(implementation& s, task& t)
	{
		const auto key = key_of(s.pop(t));
		const auto object = s.pop(t);
		s.push(t, s.owner->get(object, key));
		return false;
	}

	bool runtime::implementation::op_set(implementation& s, task& t)
	{
		const auto item = s.pop(t);
		const auto key = key_of(s.pop(t));
		const auto object = s.pop(t);
		s.owner->set(object, key, item);
		s.push(t, item);
		return false;
	}

	bool runtime::implementation::op_array(implementation& s, task& t)
	{
		const auto args = s.arguments(t, s.operand(t));
		s.push(t, s.owner->make_array(args));
		return false;
	}

	bool runtime::implementation::op_struct(implementation& s, task& t)
	{
		s.push(t, s.owner->make_struct());
		return false;
	}

	bool runtime::implementation::op_pop(implementation& s, task& t)
	{
		s.pop(t);
		return false;
	}

	bool runtime::implementation::op_duplicate(implementation& s, task& t)
	{
		s.push(t, t.stack.back());
		return false;
	}

	template <value (*Operation)(const value&, const value&)>
	bool runtime::implementation::binary(implementation& s, task& t)
	{
		const auto b = s.pop(t), a = s.pop(t);
		s.push(t, Operation(a, b));
		return false;
	}

	template <class Compare> bool runtime::implementation::compare(implementation& s, task& t)
	{
		const auto b = s.pop(t), a = s.pop(t);
		if (const auto text = std::get_if<std::string>(&a))
		{
			const auto other = std::get_if<std::string>(&b);
			if (!other)
			{
				throw std::runtime_error("incompatible comparison operands");
			}
			s.push(t, Compare{}(*text, *other));
		}
		else if (const auto x = std::get_if<int64_t>(&a); x && std::holds_alternative<int64_t>(b))
		{
			s.push(t, Compare{}(*x, std::get<int64_t>(b)));
		}
		else
		{
			s.push(t, Compare{}(numeric_order(a, b), 0));
		}
		return false;
	}

	bool runtime::implementation::op_equal(implementation& s, task& t)
	{
		const auto b = s.pop(t), a = s.pop(t);
		s.push(t, same(a, b));
		return false;
	}

	bool runtime::implementation::op_not_equal(implementation& s, task& t)
	{
		const auto b = s.pop(t), a = s.pop(t);
		s.push(t, !same(a, b));
		return false;
	}

	bool runtime::implementation::op_negate(implementation& s, task& t)
	{
		const auto v = s.pop(t);
		if (const auto n = std::get_if<int64_t>(&v))
		{
			if (*n == INT64_MIN)
			{
				throw std::runtime_error("integer negation overflow");
			}
			s.push(t, -*n);
		}
		else
		{
			s.push(t, finite(-number(v)));
		}
		return false;
	}

	bool runtime::implementation::op_not(implementation& s, task& t)
	{
		s.push(t, !truthy(s.pop(t)));
		return false;
	}

	bool runtime::implementation::op_jump(implementation& s, task& t)
	{
		const auto target = s.operand(t);
		t.frames.back().pc = target;
		return false;
	}

	bool runtime::implementation::op_jump_false(implementation& s, task& t)
	{
		const auto target = s.operand(t);
		if (!truthy(s.pop(t)))
		{
			t.frames.back().pc = target;
		}
		return false;
	}

	bool runtime::implementation::op_call(implementation& s, task& t)
	{
		const auto fn = s.operand(t), count = s.operand(t);
		s.call(t, fn, s.arguments(t, count));
		return false;
	}

	bool runtime::implementation::op_spawn(implementation& s, task& t)
	{
		const auto fn = s.operand(t), count = s.operand(t);
		const auto id = s.create_task(fn, s.arguments(t, count), t.self);
		t.bootstrap_child = id;
		s.tasks.at(id).bootstrap_parent = t.reference.id;
		s.ready.push_front(id);
		s.push(t, task_ref{s.epoch, id});
		return true;
	}

	bool runtime::implementation::op_spawn_on(implementation& s, task& t)
	{
		const auto fn = s.operand(t), count = s.operand(t);
		auto args = s.arguments(t, count);
		const auto receiver = s.pop(t);
		const auto* entity = std::get_if<entity_ref>(&receiver);
		if (!entity || !s.owner->valid(*entity))
		{
			throw std::runtime_error("spawn_on requires a current entity receiver");
		}
		const auto id = s.create_task(fn, std::move(args), *entity);
		t.bootstrap_child = id;
		s.tasks.at(id).bootstrap_parent = t.reference.id;
		s.ready.push_front(id);
		s.push(t, task_ref{s.epoch, id});
		return true;
	}

	bool runtime::implementation::op_native(implementation& s, task& t)
	{
		const auto index = s.operand(t), count = s.operand(t);
		const auto args = s.arguments(t, count);
		for (const auto& v : args)
		{
			s.validate_value(v);
		}
		s.push(t, s.bindings.at(index)(*s.owner, args, t.self));
		return false;
	}

	bool runtime::implementation::op_return(implementation& s, task& t)
	{
		const auto result = s.pop(t);
		for (const auto& local : t.frames.back().locals)
		{
			s.heap_used -= value_bytes(local);
		}
		t.stack.resize(t.frames.back().stack_base);
		t.frames.pop_back();
		if (t.frames.empty())
		{
			t.status = task_status::complete;
			--s.active_tasks;
			for (const auto& sub : t.cancellations)
			{
				s.heap_used -= value_bytes(sub.target) + sub.name.size();
			}
			t.cancellations.clear();
			s.wake_parent(t);
			return true;
		}
		s.push(t, result);
		return false;
	}

	bool runtime::implementation::op_wait(implementation& s, task& t)
	{
		const auto seconds = number(s.pop(t));
		if (seconds < 0 || !std::isfinite(seconds) || seconds > 86400 * 365)
		{
			throw std::runtime_error("invalid wait duration");
		}
		const auto duration = static_cast<uint64_t>(std::ceil(seconds * 1000));
		if (s.now > UINT64_MAX - duration)
		{
			throw std::runtime_error("wait deadline overflow");
		}
		t.deadline = s.now + duration;
		t.update = s.update + 1;
		t.status = task_status::sleeping;
		t.exhausted_updates = 0;
		t.suspended_update = s.update;
		s.wake_parent(t);
		return true;
	}

	bool runtime::implementation::op_await(implementation& s, task& t)
	{
		const auto name = s.pop(t), target = s.pop(t);
		const auto text = std::get_if<std::string>(&name);
		if (!text || text->empty() || text->size() > 256 || !s.valid_target(target))
		{
			throw std::runtime_error("invalid event subscription");
		}
		s.charge(value_bytes(target) + text->size());
		t.waiting = {target, *text};
		++t.subscription_id;
		t.status = task_status::awaiting;
		t.exhausted_updates = 0;
		t.suspended_update = s.update;
		s.wake_parent(t);
		return true;
	}

	bool runtime::implementation::op_emit(implementation& s, task& t)
	{
		const auto args = s.arguments(t, s.operand(t));
		const auto name = s.pop(t), target = s.pop(t);
		const auto text = std::get_if<std::string>(&name);
		if (!text || !s.owner->enqueue(target, *text, args))
		{
			throw std::runtime_error("event enqueue rejected");
		}
		s.push(t, std::monostate{});
		return false;
	}

	bool runtime::implementation::op_cancel_on(implementation& s, task& t)
	{
		const auto name = s.pop(t), target = s.pop(t);
		const auto text = std::get_if<std::string>(&name);
		if (!text || text->empty() || text->size() > 256 || !s.valid_target(target))
		{
			throw std::runtime_error("invalid cancellation subscription");
		}
		if (t.cancellations.size() >= 256)
		{
			throw std::runtime_error("cancellation subscription limit exceeded");
		}
		s.charge(value_bytes(target) + text->size());
		t.cancellations.push_back({target, *text});
		s.push(t, std::monostate{});
		return false;
	}

	const std::array<runtime::implementation::handler, static_cast<size_t>(opcode::count)>
	    runtime::implementation::handlers{{op_push,
	                                       op_load,
	                                       op_store,
	                                       op_level,
	                                       op_self,
	                                       op_get,
	                                       op_set,
	                                       op_array,
	                                       op_struct,
	                                       op_pop,
	                                       op_duplicate,
	                                       binary<sum>,
	                                       binary<difference>,
	                                       binary<product>,
	                                       binary<quotient>,
	                                       binary<remainder>,
	                                       op_negate,
	                                       op_not,
	                                       op_equal,
	                                       op_not_equal,
	                                       compare<std::less<>>,
	                                       compare<std::less_equal<>>,
	                                       compare<std::greater<>>,
	                                       compare<std::greater_equal<>>,
	                                       op_jump,
	                                       op_jump_false,
	                                       op_call,
	                                       op_spawn,
	                                       op_native,
	                                       op_return,
	                                       op_wait,
	                                       op_await,
	                                       op_emit,
	                                       op_cancel_on,
	                                       op_spawn_on}};

	void runtime::implementation::run(uint64_t id, uint32_t& budget)
	{
		const auto found = tasks.find(id);
		if (found == tasks.end() || found->second.status != task_status::runnable || found->second.bootstrap_child)
		{
			return;
		}
		auto& t = found->second;
		t.last_ran_update = update;
		t.executed_update = update;
		try
		{
			while (started && t.status == task_status::runnable && budget > 0)
			{
				auto& f = t.frames.back();
				const auto& definition = program.functions.at(f.function);
				t.location = definition.locations.at(f.pc);
				const auto op = definition.code.at(f.pc++);
				--budget;
				const bool yield = handlers.at(op)(*this, t);
				process_events();
				if (yield)
				{
					return;
				}
			}
			if (t.status == task_status::runnable)
			{
				ready.push_back(id);
			}
		}
		catch (const std::exception& error)
		{
			fault(t, error.what());
		}
	}

	void runtime::implementation::update_tasks()
	{
		for (auto& [id, t] : tasks)
		{
			if (active(t) && t.self.id && !owner->valid(t.self))
			{
				cancel(t);
				continue;
			}
			if (t.status != task_status::sleeping || t.deadline > now || t.update > update)
			{
				continue;
			}
			try
			{
				t.status = task_status::runnable;
				push(t, std::monostate{});
				ready.push_back(id);
			}
			catch (const std::exception& error)
			{
				fault(t, error.what());
			}
		}
	}

	void runtime::implementation::schedule()
	{
		std::sort(ready.begin(), ready.end(),
		          [&](uint64_t a, uint64_t b)
		          {
			          const auto left = tasks.find(a), right = tasks.find(b);
			          const auto left_update = left == tasks.end() ? UINT64_MAX : left->second.last_ran_update;
			          const auto right_update = right == tasks.end() ? UINT64_MAX : right->second.last_ran_update;
			          return left_update != right_update ? left_update < right_update : a < b;
		          });
		uint32_t budget = limits.instructions_per_update;
		while (started && !ready.empty() && budget > 0)
		{
			const auto id = ready.front();
			ready.pop_front();
			run(id, budget);
		}
		if (budget > 0)
		{
			return;
		}
		for (auto& [id, t] : tasks)
		{
			if (t.status != task_status::runnable || t.executed_update != update || t.suspended_update == update)
			{
				continue;
			}
			if (++t.exhausted_updates >= limits.runaway_updates)
			{
				fault(t, "script never yields within instruction budget");
			}
		}
	}

	runtime::runtime(native_registry registry, runtime_limits limits) : state_(std::make_unique<implementation>())
	{
		if (!limits.tasks || !limits.call_frames || !limits.events || !limits.instructions_per_update ||
		    !limits.heap_bytes || !limits.runaway_updates)
		{
			throw std::runtime_error("runtime limits must be positive");
		}
		state_->owner = this;
		state_->registry = std::move(registry);
		state_->limits = limits;
	}

	runtime::~runtime() = default;

	runtime::runtime(runtime&& other) noexcept : state_(std::move(other.state_))
	{
		if (state_)
		{
			state_->owner = this;
		}
	}

	runtime& runtime::operator=(runtime&& other) noexcept
	{
		if (this != &other)
		{
			state_ = std::move(other.state_);
			if (state_)
			{
				state_->owner = this;
			}
		}
		return *this;
	}

	bool runtime::start(module program, uint64_t epoch, entity_ref self, std::string* error)
	{
		const auto diagnostics = verify(program);
		if (!diagnostics.empty())
		{
			if (error)
			{
				*error = diagnostics.front().message;
			}
			return false;
		}
		std::vector<native_callback> bindings;
		for (const auto& import : program.natives)
		{
			auto callback = state_->registry.find(import);
			if (!callback)
			{
				if (error)
				{
					*error = "unbound native: " + import.name;
				}
				return false;
			}
			bindings.push_back(std::move(callback));
		}
		if (!epoch || epoch <= state_->epoch || (self.id && self.epoch != epoch))
		{
			if (error)
			{
				*error = "invalid session epoch";
			}
			return false;
		}
		stop();
		auto& s = *state_;
		s.epoch = epoch;
		s.program = std::move(program);
		s.bindings = std::move(bindings);
		try
		{
			s.level = s.create_object(false);
			s.started = true;
			s.ready.push_back(s.create_task(s.program.entry, {}, self));
			return true;
		}
		catch (const std::exception& e)
		{
			if (error)
			{
				*error = e.what();
			}
			stop();
			return false;
		}
	}

	void runtime::stop()
	{
		auto& s = *state_;
		if (s.advancing)
		{
			throw std::runtime_error("runtime cannot stop inside a native callback");
		}
		s.started = false;
		s.program = {};
		s.bindings.clear();
		s.objects.clear();
		s.entity_objects.clear();
		s.tasks.clear();
		s.ready.clear();
		s.events.clear();
		s.faults.clear();
		s.level = {};
		s.next_task = s.next_object = 1;
		s.active_tasks = 0;
		s.now = s.update = s.heap_used = 0;
	}

	void runtime::advance(uint64_t milliseconds)
	{
		auto& s = *state_;
		if (!s.started)
		{
			return;
		}
		if (s.advancing || milliseconds < s.now)
		{
			throw std::runtime_error("non-monotonic or recursive runtime update");
		}
		s.advancing = true;

		struct reset_guard
		{
			bool& flag;

			~reset_guard()
			{
				flag = false;
			}
		} guard{s.advancing};

		s.now = milliseconds;
		++s.update;
		try
		{
			s.process_events();
			s.update_tasks();
			s.schedule();
			if (s.started)
			{
				s.collect();
			}
		}
		catch (const std::exception& error)
		{
			s.fault_session(error.what());
		}
		catch (...)
		{
			s.fault_session("unknown native/runtime failure");
		}
	}

	bool runtime::enqueue(value target, std::string name, std::vector<value> payload)
	{
		auto& s = *state_;
		if (!s.started || name.empty() || name.size() > 256 || !s.valid_target(target) || payload.size() > 256 ||
		    s.events.size() >= s.limits.events)
		{
			return false;
		}
		try
		{
			for (const auto& item : payload)
			{
				s.validate_value(item);
			}
		}
		catch (const std::exception&)
		{
			return false;
		}
		implementation::queued_event e;
		e.payload = std::move(payload);
		for (const auto& [id, t] : s.tasks)
		{
			if (!s.active(t))
			{
				continue;
			}
			if (std::ranges::any_of(t.cancellations, [&](const implementation::subscription& sub)
			                        { return sub.name == name && same(sub.target, target); }))
			{
				e.cancel.push_back(id);
			}
			if (t.status == task_status::awaiting && t.waiting.name == name && same(t.waiting.target, target))
			{
				e.resume.emplace_back(id, t.subscription_id);
			}
		}
		if (e.cancel.empty() && e.resume.empty())
		{
			return true;
		}
		size_t bytes = 0;
		for (const auto& item : e.payload)
		{
			bytes += value_bytes(item);
		}
		try
		{
			s.charge(bytes);
		}
		catch (const std::exception&)
		{
			return false;
		}
		s.events.push_back(std::move(e));
		return true;
	}

	void runtime::cancel_entity(entity_ref reference)
	{
		for (auto& [id, t] : state_->tasks)
		{
			if (state_->active(t) && t.self == reference)
			{
				state_->cancel(t);
			}
		}
		state_->entity_objects.erase(reference);
	}

	void runtime::set_entity_validator(std::function<bool(entity_ref)> validator)
	{
		state_->validator = std::move(validator);
	}

	bool runtime::valid(entity_ref reference) const
	{
		return state_->started && reference.epoch == state_->epoch && reference.id && reference.generation &&
		       (!state_->validator || state_->validator(reference));
	}

	bool runtime::running() const
	{
		return state_->started;
	}

	uint64_t runtime::epoch() const
	{
		return state_->epoch;
	}

	value runtime::level() const
	{
		return state_->level;
	}

	value runtime::make_array(std::span<const value> items)
	{
		const auto reference = state_->create_object(true);
		for (size_t i = 0; i < items.size(); ++i)
		{
			set(reference, static_cast<int64_t>(i), items[i]);
		}
		return reference;
	}

	value runtime::make_struct()
	{
		return state_->create_object(false);
	}

	value runtime::get(const value& object, const field_key& key) const
	{
		const auto& resolved = state_->resolve(object);
		const auto& fields = resolved.fields;
		const auto text = std::get_if<std::string>(&key);
		if (resolved.array && text && (*text == "size" || *text == "length"))
		{
			return static_cast<int64_t>(resolved.integer_fields);
		}
		const auto found = fields.find(key);
		return found == fields.end() ? value{} : found->second;
	}

	void runtime::set(const value& reference, field_key key, value item)
	{
		state_->validate_value(item);
		auto& object = state_->resolve(reference);
		const auto text_key = std::get_if<std::string>(&key);
		if (object.array && text_key && (*text_key == "size" || *text_key == "length"))
		{
			throw std::runtime_error("array size is read-only");
		}
		if (!object.array && !std::holds_alternative<std::string>(key))
		{
			throw std::runtime_error("struct field key must be a string");
		}
		const auto found = object.fields.find(key);
		size_t extra = value_bytes(item);
		if (found != object.fields.end())
		{
			const auto previous = value_bytes(found->second);
			if (extra > previous)
			{
				state_->charge(extra - previous);
			}
			else
			{
				state_->heap_used -= previous - extra;
			}
			found->second = std::move(item);
			return;
		}
		extra += sizeof(field_key) + 64;
		if (const auto text = std::get_if<std::string>(&key))
		{
			extra += text->size();
		}
		state_->charge(extra);
		const bool integer_key = std::holds_alternative<int64_t>(key);
		object.fields.emplace(std::move(key), std::move(item));
		if (integer_key)
		{
			++object.integer_fields;
		}
	}

	std::vector<value> runtime::array_values(const value& reference) const
	{
		const auto& object = state_->resolve(reference);
		if (!object.array)
		{
			throw std::runtime_error("array required");
		}
		std::vector<value> result;
		for (const auto& [key, item] : object.fields)
		{
			if (std::holds_alternative<int64_t>(key))
			{
				result.push_back(item);
			}
		}
		return result;
	}

	std::vector<task_snapshot> runtime::tasks() const
	{
		std::vector<task_snapshot> result;
		for (const auto& [id, t] : state_->tasks)
		{
			std::string fn;
			if (!t.frames.empty())
			{
				fn = state_->program.functions.at(t.frames.back().function).name;
			}
			result.push_back({t.reference, t.status, std::move(fn), t.location});
		}
		return result;
	}

	const std::vector<runtime_fault>& runtime::faults() const
	{
		return state_->faults;
	}
}
