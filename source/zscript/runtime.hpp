#pragma once
#include "module.hpp"
#include <functional>
#include <memory>
#include <optional>

namespace zscript
{
	struct entity_ref
	{
		uint64_t epoch = 0;
		uint32_t kind = 0, id = 0, generation = 0;
		auto operator<=>(const entity_ref&) const = default;
	};

	struct task_ref
	{
		uint64_t epoch = 0, id = 0;
		auto operator<=>(const task_ref&) const = default;
	};

	struct object_ref
	{
		uint64_t epoch = 0, id = 0;
		auto operator<=>(const object_ref&) const = default;
	};

	using value = std::variant<std::monostate, bool, int64_t, double, std::string, entity_ref, task_ref, object_ref>;
	using field_key = std::variant<int64_t, std::string>;
	class runtime;
	using native_callback = std::function<value(runtime&, std::span<const value>, entity_ref)>;

	class native_registry
	{
	  public:
		void bind(native_import signature, native_callback callback);
		native_callback find(const native_import& signature) const;

	  private:
		struct binding
		{
			native_import signature;
			native_callback callback;
		};

		std::vector<binding> bindings_;
	};

	struct runtime_limits
	{
		uint32_t tasks = 2048, call_frames = 128, events = 4096, instructions_per_update = 100000;
		size_t heap_bytes = 32 * 1024 * 1024;
		uint32_t runaway_updates = 8;
	};
	enum class task_status
	{
		runnable,
		sleeping,
		awaiting,
		complete,
		cancelled,
		faulted
	};

	struct task_snapshot
	{
		task_ref reference;
		task_status status;
		std::string function;
		source_location location;
	};

	struct runtime_fault
	{
		task_ref task;
		source_location location;
		std::string message;
	};

	class runtime
	{
	  public:
		explicit runtime(native_registry registry = {}, runtime_limits limits = {});
		~runtime();
		runtime(runtime&&) noexcept;
		runtime& operator=(runtime&&) noexcept;
		runtime(const runtime&) = delete;
		runtime& operator=(const runtime&) = delete;
		bool start(module program, uint64_t epoch, entity_ref self = {}, std::string* error = nullptr);
		void stop();
		void advance(uint64_t milliseconds);
		bool enqueue(value target, std::string name, std::vector<value> payload = {});
		void cancel_entity(entity_ref reference);
		void set_entity_validator(std::function<bool(entity_ref)> validator);
		bool valid(entity_ref reference) const;
		bool running() const;
		uint64_t epoch() const;
		value level() const;
		value make_array(std::span<const value> items = {});
		value make_struct();
		value get(const value& object, const field_key& key) const;
		void set(const value& object, field_key key, value item);
		std::vector<value> array_values(const value& object) const;
		std::vector<task_snapshot> tasks() const;
		const std::vector<runtime_fault>& faults() const;

	  private:
		struct implementation;
		std::unique_ptr<implementation> state_;
	};

	bool truthy(const value& item);
	double number(const value& item);
	std::string display(const value& item);
}
