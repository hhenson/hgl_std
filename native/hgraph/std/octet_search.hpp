// The first place where octets lie in others that come block by block, for the provider
// of std.text (hgl_std#103).
// Written by hand: no module is called std.octet_search, so `hgl prepare` writes no
// header of this name. It uses no header of hgraph.
// Every definition is here and `inline`: a provider is one source file for each module,
// so another provider in the program can share this search.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace hgl_std {

// Where a block begins and ends changes no result. It copies no more of a block than its
// two ends, each shorter than what is sought.
class OctetSearch {
public:
    // `sought` stays where it is for as long as the search. An empty one is found at 0.
    explicit OctetSearch(std::string_view sought);

    // Takes the next block, of any length. Once there is a match it does nothing.
    void feed(std::string_view block);

    // The position at which the first match begins, counted from the first block's start.
    std::optional<std::size_t> found() const { return found_; }

private:
    std::string_view sought_;
    std::size_t before_ = 0;  // the octets of the blocks so far
    std::string tail_;        // the last of them: all that a match can have begun in
    std::optional<std::size_t> found_;
};

inline OctetSearch::OctetSearch(std::string_view sought) : sought_(sought) {
    if (sought_.empty()) found_ = 0;
}

inline void OctetSearch::feed(std::string_view block) {
    if (found_) return;
    // A match that lies across a cut has at most this many octets on each side of it.
    const std::size_t most = sought_.size() - 1;
    if (const std::size_t kept = tail_.size(); kept != 0) {
        tail_ += block.substr(0, most);
        // One that began in an earlier block comes first. None here lies in `block` alone.
        if (const auto at = tail_.find(sought_); at != std::string::npos) {
            found_ = before_ - kept + at;
            return;
        }
    }
    if (const auto inside = block.find(sought_); inside != std::string_view::npos) {
        found_ = before_ + inside;
        return;
    }
    before_ += block.size();
    if (block.size() >= most) {
        tail_ = block.substr(block.size() - most);
    } else if (tail_.empty()) {
        tail_ = block;
    } else if (tail_.size() > most) {
        tail_.erase(0, tail_.size() - most);
    }
}

}  // namespace hgl_std
