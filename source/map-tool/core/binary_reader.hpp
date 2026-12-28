#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

namespace map_tool
{
	class binary_reader
	{
	public:
		explicit binary_reader(const std::span<const uint8_t> data) : data_(data) {}

		template <typename T>
		T read()
		{
			T value{};
			if (pos_ + sizeof(T) > data_.size())
			{
				failed_ = true;
				pos_ = data_.size();
				return value;
			}
			std::memcpy(&value, data_.data() + pos_, sizeof(T));
			pos_ += sizeof(T);
			return value;
		}

		uint8_t u8() { return read<uint8_t>(); }
		uint16_t u16() { return read<uint16_t>(); }
		int16_t i16() { return read<int16_t>(); }
		uint32_t u32() { return read<uint32_t>(); }
		int32_t i32() { return read<int32_t>(); }
		float f32() { return read<float>(); }

		std::string cstr()
		{
			std::string out;
			while (pos_ < data_.size() && data_[pos_] != 0)
			{
				out.push_back(static_cast<char>(data_[pos_++]));
			}
			if (pos_ >= data_.size())
			{
				failed_ = true;
				return out;
			}
			++pos_;
			return out;
		}

		std::string cstr_at(const size_t offset) const
		{
			std::string out;
			for (size_t i = offset; i < data_.size() && data_[i] != 0; ++i)
			{
				out.push_back(static_cast<char>(data_[i]));
			}
			return out;
		}

		void skip(const size_t count)
		{
			if (pos_ + count > data_.size())
			{
				failed_ = true;
				pos_ = data_.size();
				return;
			}
			pos_ += count;
		}

		void seek(const size_t offset)
		{
			if (offset > data_.size())
			{
				failed_ = true;
				pos_ = data_.size();
				return;
			}
			pos_ = offset;
		}

		size_t position() const { return pos_; }
		size_t size() const { return data_.size(); }
		bool at_end() const { return pos_ >= data_.size(); }
		bool failed() const { return failed_; }

	private:
		std::span<const uint8_t> data_;
		size_t pos_ = 0;
		bool failed_ = false;
	};
}
