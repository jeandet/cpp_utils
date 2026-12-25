#define CATCH_CONFIG_MAIN
#include <catch2/catch_test_macros.hpp>
#include <cpp_utils.hpp>
#include <cstdint>
#include <serde/serde.hpp>
#include <stdexcept>
#include <vector>

namespace
{
// An exact-size heap copy, so that sanitizers see any read past its end.
std::vector<uint8_t> cut(const std::vector<uint8_t>& bytes, std::size_t size)
{
    return { bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size) };
}

template <typename T>
void refuses_any_cut_of(const std::vector<uint8_t>& bytes)
{
    REQUIRE_NOTHROW(cpp_utils::serde::deserialize<T>(bytes));
    for (std::size_t size = 0; size < bytes.size(); ++size)
    {
        CAPTURE(size);
        REQUIRE_THROWS_AS(cpp_utils::serde::deserialize<T>(cut(bytes, size)), std::runtime_error);
    }
}

struct sized_array
{
    int32_t count;
    cpp_utils::serde::dynamic_array<0, uint16_t> values;

    std::size_t field_size(const cpp_utils::serde::dynamic_array<0, uint16_t>&) const
    {
        return static_cast<std::size_t>(count);
    }
};

struct sized_bytes
{
    int32_t bytes;
    cpp_utils::serde::dynamic_array_bytes<0, char> values;

    std::size_t field_size(const cpp_utils::serde::dynamic_array_bytes<0, char>&) const
    {
        return static_cast<std::size_t>(bytes);
    }
};

struct point
{
    uint8_t x;
    uint8_t y;
};

struct sized_points
{
    int32_t count;
    cpp_utils::serde::dynamic_array<0, point> values;

    std::size_t field_size(const cpp_utils::serde::dynamic_array<0, point>&) const
    {
        return static_cast<std::size_t>(count);
    }
};

struct sized_arrays
{
    int32_t count;
    cpp_utils::serde::dynamic_array<0, sized_array> values;

    std::size_t field_size(const cpp_utils::serde::dynamic_array<0, sized_array>&) const
    {
        return static_cast<std::size_t>(count);
    }
};
}

TEST_CASE("Reading a value past the end of the input is refused", "[serde]")
{
    struct values
    {
        uint8_t a;
        uint32_t b;
        cpp_utils::serde::static_array<uint16_t, 2> c;
        cpp_utils::serde::unused<uint16_t> d;
    };
    refuses_any_cut_of<values>({ 1, 2, 0, 0, 0, 3, 0, 4, 0, 5, 0 });
}

TEST_CASE("Reading from an offset past the end of the input is refused", "[serde]")
{
    const std::vector<uint8_t> bytes { 1, 2, 3, 4 };
    for (const auto offset : { std::size_t { 3 }, std::size_t { 4 }, std::size_t { 5 },
             ~std::size_t { 0 } })
        REQUIRE_THROWS_AS(cpp_utils::serde::deserialize<point>(bytes, offset), std::runtime_error);
    REQUIRE(cpp_utils::serde::deserialize<point>(bytes, 2).y == 4);
}

TEST_CASE("Arrays longer than the input are refused before allocating them", "[serde]")
{
    refuses_any_cut_of<sized_array>({ 2, 0, 0, 0, 1, 0, 2, 0 });
    refuses_any_cut_of<sized_bytes>({ 2, 0, 0, 0, 1, 2 });
    refuses_any_cut_of<sized_points>({ 2, 0, 0, 0, 1, 2, 3, 4 });
    const std::vector<uint8_t> minus_one { 0xff, 0xff, 0xff, 0xff, 1, 2, 3, 4 };
    REQUIRE_THROWS_AS(cpp_utils::serde::deserialize<sized_array>(minus_one), std::runtime_error);
    REQUIRE_THROWS_AS(cpp_utils::serde::deserialize<sized_bytes>(minus_one), std::runtime_error);
    REQUIRE_THROWS_AS(cpp_utils::serde::deserialize<sized_points>(minus_one), std::runtime_error);
}

TEST_CASE("Arrays of elements without a fixed size grow with the input", "[serde]")
{
    const std::vector<uint8_t> bytes { 2, 0, 0, 0, 1, 0, 0, 0, 7, 0, 2, 0, 0, 0, 8, 0, 9, 0 };
    refuses_any_cut_of<sized_arrays>(bytes);
    const auto read = cpp_utils::serde::deserialize<sized_arrays>(bytes);
    REQUIRE(read.values.size() == 2);
    REQUIRE(read.values[0].values[0] == 7);
    REQUIRE(read.values[1].values[1] == 9);

    // 2^31 - 1 elements would take more than 60 GB.
    auto huge = bytes;
    huge[0] = huge[1] = huge[2] = 0xff;
    huge[3] = 0x7f;
    REQUIRE_THROWS_AS(cpp_utils::serde::deserialize<sized_arrays>(huge), std::runtime_error);
}

TEST_CASE("A bounded string needs its terminator or its full length", "[serde]")
{
    struct name
    {
        cpp_utils::serde::bounded_string<4> value;
    };
    const auto read = [](std::vector<uint8_t> bytes)
    { return cpp_utils::serde::deserialize<name>(bytes).value.value; };
    REQUIRE(read({ 'a', 'b', 'c', 'd' }) == "abcd");
    REQUIRE(read({ 'a', 0 }) == "a");
    REQUIRE_THROWS_AS(read({ 'a', 'b' }), std::runtime_error);
    REQUIRE_THROWS_AS(read({}), std::runtime_error);
}

TEST_CASE("Arrays that go to the end of the input are empty past it", "[serde]")
{
    struct padded
    {
        cpp_utils::serde::padding_bytes_t<4, 0> padding;
        cpp_utils::serde::dynamic_array_until_eof<uint16_t> values;
    };
    REQUIRE(cpp_utils::serde::deserialize<padded>(std::vector<uint8_t> { 0, 0 }).values.size() == 0);
}
