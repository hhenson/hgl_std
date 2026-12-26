// The provider of module std.text for hgraph. hgl prepare wrote this file once and
// does not change it. Define here each function text.hpp declares.
#include "text.hpp"

#include "lower_table.hpp"
#include "octet_search.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string_view>

// A text is UTF-8, and HGL makes no text that is not. In UTF-8 one character's bytes
// never match inside another's, so a match of bytes is a match of characters.
namespace
{
constexpr bool continues(char byte)
{
    return (static_cast<unsigned char>(byte) & 0xC0) == 0x80;
}

// The number of characters: of the bytes that start one.
::hgraph::Int characters(std::string_view text)
{
    return std::count_if(text.begin(), text.end(), [](char byte) { return !continues(byte); });
}

// The byte that is `count` characters after `from`, or the end of the text.
std::size_t skip(std::string_view text, std::size_t from, ::hgraph::Int count)
{
    for (; count > 0 && from < text.size(); --count)
        do ++from;
        while (from < text.size() && continues(text[from]));
    return from;
}

// The character that starts at `at`, which moves to the next one.
char32_t next(std::string_view text, std::size_t& at)
{
    const auto first = static_cast<unsigned char>(text[at++]);
    if (first < 0x80) return first;
    char32_t character = first < 0xE0 ? first & 0x1F : first < 0xF0 ? first & 0x0F : first & 0x07;
    while (at < text.size() && continues(text[at]))
        character = character << 6 | (static_cast<unsigned char>(text[at++]) & 0x3F);
    return character;
}

// The character that ends before `at`, which moves to its start.
char32_t previous(std::string_view text, std::size_t& at)
{
    do --at;
    while (at > 0 && continues(text[at]));
    auto start = at;
    return next(text, start);
}

void append(::hgraph::Str& text, char32_t character)
{
    const auto tail = [&](int shift) { text += static_cast<char>(0x80 | (character >> shift & 0x3F)); };
    if (character < 0x80)
    {
        text += static_cast<char>(character);
    }
    else if (character < 0x800)
    {
        text += static_cast<char>(0xC0 | character >> 6);
        tail(0);
    }
    else if (character < 0x10000)
    {
        text += static_cast<char>(0xE0 | character >> 12);
        tail(6);
        tail(0);
    }
    else
    {
        text += static_cast<char>(0xF0 | character >> 18);
        tail(12);
        tail(6);
        tail(0);
    }
}

// Unicode's property White_Space (STDTEXT-15).
constexpr bool white_space(char32_t character)
{
    return (character >= 0x09 && character <= 0x0D) || character == 0x20 || character == 0x85 ||
           character == 0xA0 || character == 0x1680 || (character >= 0x2000 && character <= 0x200A) ||
           character == 0x2028 || character == 0x2029 || character == 0x202F || character == 0x205F ||
           character == 0x3000;
}

namespace table = ::hgl_std::lower_table;

// The last entry that starts at or before the character, or null.
template <typename Entry, std::size_t Size>
const Entry* entry_for(const Entry (&entries)[Size], char32_t character)
{
    const auto after = std::upper_bound(std::begin(entries), std::end(entries), character,
                                        [](char32_t sought, const Entry& entry) { return sought < entry.first; });
    return after == std::begin(entries) ? nullptr : after - 1;
}

template <std::size_t Size>
bool in(const table::Range (&ranges)[Size], char32_t character)
{
    const auto* range = entry_for(ranges, character);
    return range != nullptr && character <= range->last;
}

// Unicode's condition Final_Sigma for the sigma at [begin, end): before it a cased
// character and then only case-ignorable ones, and after it no such sequence, read
// the other way. A character can be both, and is then taken as cased. Each search
// stops at the next cased character, a sigma among them, so a text is read at most
// three times.
bool final_sigma(std::string_view text, std::size_t begin, std::size_t end)
{
    bool after_cased = false;
    while (!after_cased && begin > 0)
    {
        const auto character = previous(text, begin);
        after_cased = in(table::cased, character);
        if (!after_cased && !in(table::case_ignorable, character)) break;
    }
    if (!after_cased) return false;
    while (end < text.size())
    {
        const auto character = next(text, end);
        if (in(table::cased, character)) return false;
        if (!in(table::case_ignorable, character)) break;
    }
    return true;
}

void append_lower(::hgraph::Str& text, char32_t character)
{
    for (const auto& special : table::specials)
        if (special.from == character)
        {
            for (const auto part : special.to) append(text, part);
            return;
        }
    const auto* run = entry_for(table::runs, character);
    if (run != nullptr && character <= run->last && (character - run->first) % run->step == 0)
        character = static_cast<char32_t>(static_cast<std::int32_t>(character) + run->offset);
    append(text, character);
}
}

namespace hgl_native::std_hgl::text_hgl::n_
{
// STDTEXT-2 to STDTEXT-6.
::hglrt::list<::hgraph::Str> split_text_hgl(const ::hgraph::Str& text_hgl, const ::hgraph::Str& separator_hgl)
{
    // `separator_hgl` is not empty: `split` has checked it (STDTEXT-8).
    ::hglrt::list<::hgraph::Str> fields;
    ::hgraph::Str::size_type begin = 0;
    for (auto found = text_hgl.find(separator_hgl); found != ::hgraph::Str::npos;
         found = text_hgl.find(separator_hgl, begin))
    {
        fields.push_back(text_hgl.substr(begin, found - begin));
        begin = found + separator_hgl.size();
    }
    fields.push_back(text_hgl.substr(begin));
    return fields;
}

// STD-39, STDTEXT-9, STDTEXT-12.
::hgraph::Str slice_text_hgl(const ::hgraph::Str& text_hgl, bool holds_begin_hgl, bool holds_end_hgl,
                             ::hgraph::Int begin_hgl, ::std::optional<::hgraph::Int> end_hgl)
{
    const auto size = characters(text_hgl);
    // A position past the end is the end, before one is added to it: no sum overflows.
    const auto position = [size](::hgraph::Int given) { return std::min(given < 0 ? given + size : given, size); };
    // The first position held, and the one after the last.
    auto first = position(begin_hgl) + (holds_begin_hgl ? 0 : 1);
    const auto after = end_hgl ? position(*end_hgl) + (holds_end_hgl ? 1 : 0) : size;
    first = std::max<::hgraph::Int>(first, 0);
    if (after <= first) return {};
    const auto from = skip(text_hgl, 0, first);
    return text_hgl.substr(from, skip(text_hgl, from, after - first) - from);
}

// STDTEXT-12, STDTEXT-13, STDTEXT-16.
::std::optional<::hgraph::Int> find_text_hgl(const ::hgraph::Str& text_hgl, const ::hgraph::Str& sought_hgl)
{
    const auto found = text_hgl.find(sought_hgl);
    if (found == ::hgraph::Str::npos) return ::std::nullopt;
    return characters(std::string_view(text_hgl).substr(0, found));
}

// STDTEXT-12, STDTEXT-13, STDTEXT-16.
::std::optional<::hgraph::Int> find_bytes_hgl(const ::hglrt::bytes& data_hgl, const ::hglrt::bytes& sought_hgl)
{
    if (sought_hgl.empty()) return 0;
    if (sought_hgl.size() > data_hgl.size()) return ::std::nullopt;
    const auto joined = sought_hgl.in_one_block();  // which copies nothing where it is one
    const auto sought = *joined.one_block();
    ::std::optional<std::size_t> found;
    if (const auto block = data_hgl.one_block())
    {
        if (const auto at = block->find(sought); at != std::string_view::npos) found = at;
    }
    else
    {
        ::hgl_std::OctetSearch search(sought);
        data_hgl.each_block([&search](::std::string_view each) { search.feed(each); });
        found = search.found();
    }
    if (!found) return ::std::nullopt;
    return static_cast<::hgraph::Int>(*found);
}

// STDTEXT-15.
::hgraph::Str trim_text_hgl(const ::hgraph::Str& text_hgl)
{
    std::size_t begin = 0;
    for (auto at = begin; at < text_hgl.size() && white_space(next(text_hgl, at));) begin = at;
    auto end = text_hgl.size();
    for (auto at = end; at > begin && white_space(previous(text_hgl, at));) end = at;
    return text_hgl.substr(begin, end - begin);
}

// STDTEXT-19 to STDTEXT-22.
::hgraph::Str lower_text_hgl(const ::hgraph::Str& text_hgl)
{
    ::hgraph::Str lower;
    lower.reserve(text_hgl.size());
    for (std::size_t at = 0; at < text_hgl.size();)
    {
        const auto begin = at;
        const auto character = next(text_hgl, at);
        if (character == U'\u03A3' && final_sigma(text_hgl, begin, at))
            append(lower, U'\u03C2');
        else
            append_lower(lower, character);
    }
    return lower;
}
}
