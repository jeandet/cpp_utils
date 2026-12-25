/*------------------------------------------------------------------------------
-- The MIT License (MIT)
--
-- Copyright © 2024, Laboratory of Plasma Physics- CNRS
--
-- Permission is hereby granted, free of charge, to any person obtaining a copy
-- of this software and associated documentation files (the “Software”), to deal
-- in the Software without restriction, including without limitation the rights
-- to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
-- of the Software, and to permit persons to whom the Software is furnished to do
-- so, subject to the following conditions:
--
-- The above copyright notice and this permission notice shall be included in all
-- copies or substantial portions of the Software.
--
-- THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
-- INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
-- PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
-- HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
-- OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
-- SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
-------------------------------------------------------------------------------*/
/*-- Author : Alexis Jeandet
-- Mail : alexis.jeandet@member.fsf.org
----------------------------------------------------------------------------*/
#pragma once
#include "../endianness/endianness.hpp"
#include "../reflexion/reflection.hpp"
#include "../types/concepts.hpp"
#include "context.hpp"
#include "special_fields.hpp"
#include <algorithm>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>

namespace cpp_utils::serde
{

SPLIT_FIELDS_FW_DECL(constexpr std::size_t, deserialize_fields, );

namespace details
{

    template <typename input_t>
    std::span<const std::byte> to_byte_view(const input_t& input)
    {
        return std::as_bytes(std::span { input });
    }

    [[nodiscard]] constexpr std::size_t bytes_left(
        std::size_t input_size, std::size_t offset) noexcept
    {
        return offset < input_size ? input_size - offset : 0;
    }

    [[noreturn]] inline void throw_past_end(std::size_t input_size, std::size_t offset)
    {
        throw std::runtime_error { "Can't read a field at offset " + std::to_string(offset)
            + ": it goes past the end of the input (" + std::to_string(input_size) + " bytes)" };
    }

    // Counts and offsets come from the input itself, so a damaged one can ask for anything.
    constexpr void check_holds(std::size_t input_size, std::size_t offset, std::size_t count,
        std::size_t element_size)
    {
        if (count > bytes_left(input_size, offset) / element_size) [[unlikely]]
            throw_past_end(input_size, offset);
    }

    std::size_t _load_value_from_memory(std::span<const std::byte> input, std::size_t offset,
        types::concepts::fundamental_type auto& dest, const auto& parent_composite)
    {
        using T = std::decay_t<decltype(dest)>;
        using parent_composite_t = std::decay_t<decltype(parent_composite)>;
        check_holds(std::size(input), offset, 1, sizeof(T));
        dest = endianness::decode<endianness_t<parent_composite_t>, T>(
            reinterpret_cast<const char*>(input.data()) + offset);
        return offset + sizeof(T);
    }

    std::size_t _load_values_from_memory(std::span<const std::byte> input, std::size_t offset,
        types::concepts::fundamental_type auto* dest, std::size_t count,
        const auto& parent_composite)
    {
        using T = std::decay_t<decltype(*dest)>;
        using parent_composite_t = std::decay_t<decltype(parent_composite)>;
        check_holds(std::size(input), offset, count, sizeof(T));
        endianness::decode_v<endianness_t<parent_composite_t>, T>(
            reinterpret_cast<const char*>(input.data()) + offset, count * sizeof(T), dest);
        return offset + sizeof(T) * count;
    }
}

std::size_t load_value(const auto& input, std::size_t offset,
    types::concepts::fundamental_type auto& dest, const auto& parent_composite)
{
    return details::_load_value_from_memory(
        details::to_byte_view(input), offset, dest, parent_composite);
}

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, types::concepts::fundamental_type auto& field)
{
    (void)context;
    return load_value(parsing_context, offset, field, parent_composite);
}

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, types::concepts::enum_type auto& field)
{
    // Not a reinterpret_cast to underlying_t&: writing an enum through its underlying type breaks
    // aliasing rules, and optimizers then read back the enum's previous value.
    using enum_t = std::decay_t<decltype(field)>;
    std::underlying_type_t<enum_t> value {};
    const auto end = load_field(parent_composite, parsing_context, offset, context, value);
    field = static_cast<enum_t>(value);
    return end;
}

template <typename field_t>
concept dyn_array_field = dynamic_array_field<field_t> && !dynamic_array_until_eof_field<field_t>;

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, dyn_array_field auto& array_field)
{
    using array_field_t = std::decay_t<decltype(array_field)>;
    using field_t = typename array_field_t::value_type;
    const auto count = details::resolve_field_size(parent_composite, array_field, context);
    if (count > 0)
    {
        if constexpr (std::is_compound_v<field_t>)
        {
            array_field.clear();
            // When elements have no fixed size, nothing tells whether the input holds that many
            // before reading them.
            if constexpr (const_size_field<field_t>)
            {
                details::check_holds(std::size(details::to_byte_view(parsing_context)), offset,
                    count, reflexion::field_size<field_t>());
                array_field.reserve(count);
            }
            for (std::size_t i = 0; i < count; ++i)
            {
                array_field.emplace_back();
                offset = deserialize_fields(array_field.back(),
                    std::forward<decltype(parsing_context)>(parsing_context), offset, context);
            }
            return offset;
        }
        else
        {
            details::check_holds(std::size(details::to_byte_view(parsing_context)), offset, count,
                sizeof(field_t));
            array_field.resize(count);
            return details::_load_values_from_memory(details::to_byte_view(parsing_context),
                offset, array_field.data(), count, parent_composite);
        }
    }
    return offset;
}

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, dynamic_array_bytes_field auto& array_field)
{
    using array_field_t = std::decay_t<decltype(array_field)>;
    using field_t = typename array_field_t::value_type;
    const auto bytes = details::resolve_field_size(parent_composite, array_field, context);
    const auto count = bytes / sizeof(field_t);
    details::check_holds(
        std::size(details::to_byte_view(parsing_context)), offset, bytes, sizeof(char));
    if (count > 0)
    {
        array_field.resize(count);
        details::_load_values_from_memory(details::to_byte_view(parsing_context), offset,
            array_field.data(), count, parent_composite);
    }
    return offset + bytes;
}

template <typename field_t>
concept dy_arr_until_eof_of_const_size = dynamic_array_until_eof_field<std::decay_t<field_t>>
    && const_size_field<typename std::decay_t<field_t>::value_type>;

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, dy_arr_until_eof_of_const_size auto& array_field)
{
    using array_field_t = std::decay_t<decltype(array_field)>;
    using field_t = typename array_field_t::value_type;
    constexpr auto field_size = reflexion::field_size<field_t>();
    const auto count = details::bytes_left(parsing_context.size(), offset) / field_size;

    if (count > 0)
    {
        array_field.resize(count);
        if constexpr (reflexion::can_split_v<field_t>)
        {
            for (std::size_t i = 0; i < count; ++i)
            {
                offset = deserialize_fields(array_field[i],
                    std::forward<decltype(parsing_context)>(parsing_context), offset, context);
            }
            return offset;
        }
        else
        {
            return details::_load_values_from_memory(details::to_byte_view(parsing_context),
                offset, array_field.data(), count, parent_composite);
        }
    }
    return offset;
}

template <typename field_t>
concept dy_arr_until_eof_of_dyn_size
    = dynamic_array_until_eof_field<field_t> && !const_size_field<typename field_t::value_type>;


constexpr inline std::size_t load_field(const auto&, auto& parsing_context, std::size_t offset,
    const auto& context, dy_arr_until_eof_of_dyn_size auto& array_field)
{
    using array_field_t = std::decay_t<decltype(array_field)>;
    using field_t = typename array_field_t::value_type;

    static_assert(std::is_compound_v<field_t>, "Only compound types are supported");
    while (offset < std::size(parsing_context))
    {
        array_field.emplace_back(field_t {});
        offset = deserialize_fields(
            array_field.back(), std::forward<decltype(parsing_context)>(parsing_context), offset,
            context);
    }
    return offset;
}

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, static_array_field auto& array_field)
{
    (void)context;
    constexpr auto count = std::decay_t<decltype(array_field)>::array_size;
    return details::_load_values_from_memory(details::to_byte_view(parsing_context), offset,
        array_field.data(), count, parent_composite);
}

template <std::size_t size, uint8_t value>
constexpr inline std::size_t load_field(const auto&, auto&, std::size_t offset, const auto&,
    padding_bytes_t<size, value>&)
{
    return offset + size;
}

constexpr inline std::size_t load_field(const auto&, auto& parsing_context, std::size_t offset,
    const auto&, bounded_string_field auto& field)
{
    using field_t = std::decay_t<decltype(field)>;
    const auto bytes = details::to_byte_view(parsing_context);
    const auto available = details::bytes_left(std::size(bytes), offset);
    const auto limit = std::min(field_t::max_len, available);
    const auto* const text = reinterpret_cast<const char*>(bytes.data()) + (limit ? offset : 0);
    const auto len = static_cast<std::size_t>(std::find(text, text + limit, '\0') - text);
    if (len == available && len < field_t::max_len)
        details::throw_past_end(std::size(bytes), offset);
    field.value = std::string { text, len };
    return offset + field_t::max_len;
}

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, scaled_field auto& field)
{
    (void)context;
    using field_t = std::decay_t<decltype(field)>;
    typename field_t::wire_type raw {};
    const auto next_offset = load_value(parsing_context, offset, raw, parent_composite);
    field.value = static_cast<typename field_t::value_type>(raw) * field_t::scale;
    return next_offset;
}

constexpr inline std::size_t load_field(const auto& parent_composite, auto& parsing_context,
    std::size_t offset, const auto& context, unused_field auto& field)
{
    using field_t = std::decay_t<decltype(field)>;
    typename field_t::value_type discarded {};
    return load_field(parent_composite, parsing_context, offset, context, discarded);
}

template <typename composite_t, typename parsing_context_t, typename context_t>
constexpr inline std::size_t load_fields(
    const composite_t&, parsing_context_t&, std::size_t offset, const context_t&)
{
    return offset;
}

template <typename composite_t, typename parsing_context_t, typename context_t, typename T>
constexpr inline std::size_t load_fields(const composite_t& r, parsing_context_t& parsing_context,
    [[maybe_unused]] std::size_t offset, const context_t& context, T&& field)
{
    using Field_t = std::decay_t<T>;
    constexpr std::size_t count = reflexion::count_members<Field_t>;
    if constexpr (reflexion::can_split_v<Field_t> && (count >= 1))
        return deserialize_fields(field, parsing_context, offset, context);
    else
        return load_field(r, parsing_context, offset, context, std::forward<T>(field));
}

template <typename composite_t, typename parsing_context_t, typename context_t, typename T,
    typename... Ts>
constexpr inline std::size_t load_fields(const composite_t& r, parsing_context_t& parsing_context,
    [[maybe_unused]] std::size_t offset, const context_t& context, T&& field, Ts&&... fields)
{
    offset = load_fields(r, parsing_context, offset, context, std::forward<T>(field));
    return load_fields(r, parsing_context, offset, context, std::forward<Ts>(fields)...);
}

SPLIT_FIELDS(constexpr std::size_t, deserialize_fields, load_fields, );

// Named parameters, not the variadic deserialize_fields: with it, a call without a context took
// the composite's first field as the context.
template <typename composite_t, typename context_t = no_context>
constexpr std::size_t deserialize(composite_t& value, auto&& parsing_context,
    std::size_t offset = 0, const context_t& context = context_t {})
{
    return deserialize_fields(
        value, std::forward<decltype(parsing_context)>(parsing_context), offset, context);
}

template <typename composite_t, typename context_t = no_context>
constexpr composite_t deserialize(auto&& parsing_context, [[maybe_unused]] std::size_t offset = 0,
    const context_t& context = context_t {})
{
    composite_t r;
    deserialize(r, std::forward<decltype(parsing_context)>(parsing_context), offset, context);
    return r;
}

}
