// Tests of hgl_std::OctetSearch (hgl_std#103).
// Build and run from the repository's top, with a C++20 compiler and nothing else:
//   g++ -std=c++20 -I native/hgraph native/hgraph/std/octet_search.cpp
//       tests/native/hgraph/std/octet_search_test.cpp -o octet_search_test && ./octet_search_test
#include "std/octet_search.hpp"

#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::string_view_literals;

namespace {

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s: failed: %s\n", __FILE__, __LINE__,   \
                         __func__, #condition);                                   \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

using Position = std::optional<std::size_t>;

Position search(std::initializer_list<std::string_view> blocks, std::string_view sought) {
    hgl_std::OctetSearch found(sought);
    for (const auto block : blocks) found.feed(block);
    return found.found();
}

// Every text of the letters a and b, up to a length.
std::vector<std::string> texts(std::size_t longest) {
    std::vector<std::string> all{""};
    for (std::size_t at = 0; at < all.size(); ++at) {
        if (all[at].size() == longest) continue;
        all.push_back(all[at] + 'a');
        all.push_back(all[at] + 'b');
    }
    return all;
}

// Each text of up to 8 letters, cut in every way, for each of up to 5: as if it had no cut.
void a_cut_changes_nothing() {
    const auto all_sought = texts(5);
    for (const auto& text : texts(8)) {
        const std::size_t places = text.empty() ? 0 : text.size() - 1;
        for (const auto& sought : all_sought) {
            const auto at = text.find(sought);
            const Position right = at == std::string::npos ? Position{} : Position{at};
            for (std::size_t cuts = 0; cuts < std::size_t{1} << places; ++cuts) {
                hgl_std::OctetSearch search(sought);
                std::size_t begin = 0;
                for (std::size_t place = 0; place < places; ++place) {
                    if ((cuts >> place & 1) == 0) continue;
                    search.feed(std::string_view(text).substr(begin, place + 1 - begin));
                    begin = place + 1;
                }
                search.feed(std::string_view(text).substr(begin));
                if (search.found() == right) continue;
                std::fprintf(stderr, "  \"%s\" in \"%s\", cut at %zx\n", sought.c_str(), text.c_str(), cuts);
                CHECK(search.found() == right);
                return;
            }
        }
    }
}

void blocks_may_be_empty() {
    CHECK(search({}, "a") == Position{});
    CHECK(search({}, "") == Position{0});
    CHECK(search({""}, "a") == Position{});
    CHECK(search({"", "a", "", "", "b", ""}, "ab") == Position{0});
}

void any_octet_is_matched() {
    CHECK(search({"\0\xFF"sv, "\0\x80"sv}, "\xFF\0\x80"sv) == Position{1});
    CHECK(search({"\r"sv, "\n\r"sv, "\n"sv}, "\n\r\n"sv) == Position{1});
}

}  // namespace

int main() {
    a_cut_changes_nothing();
    blocks_may_be_empty();
    any_octet_is_matched();
    if (failures != 0) {
        std::fprintf(stderr, "octet_search: %d checks failed\n", failures);
        return 1;
    }
    std::puts("octet_search: all checks passed");
    return 0;
}
