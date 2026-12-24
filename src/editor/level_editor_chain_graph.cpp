// NOT ORIGINAL - the level editor's chains: the graph's pure parts (ours; see level_editor_chains.h) - the links of
// rails, ladders and paths by name and the operations on them. No game here: the editor's check program
// (src/tests/editor_check.cpp) builds this file too.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include "editor/level_editor_chains.h"
#include "base/core/checked_index.h"

namespace frontend::level_editor::chains {

std::vector<uint32_t> predecessors(const Graph& graph, uint32_t name)
{
    std::vector<uint32_t> found;
    for (const auto& entry : graph) {
        if (entry.first != name && std::ranges::find(entry.second, name) != entry.second.end()) {
            found.push_back(entry.first);
        }
    }
    return found;
}

namespace {

const std::vector<uint32_t>& links_of(const Graph& graph, uint32_t name)
{
    static const std::vector<uint32_t> kNone;
    auto it = graph.find(name);
    return it == graph.end() ? kNone : it->second;
}

} // namespace

bool is_last(const Graph& graph, uint32_t name) { return links_of(graph, name).empty(); }
bool is_first(const Graph& graph, uint32_t name) { return predecessors(graph, name).empty(); }

bool extend(Graph* graph, uint32_t from, uint32_t point)
{
    if (from == point || graph->contains(point)) {
        return false;
    }
    if (is_last(*graph, from)) {
        (*graph)[from] = {point};
        (*graph)[point] = {};
        return true;
    }
    if (is_first(*graph, from)) {
        (*graph)[point] = {from};
        return true;
    }
    return false;
}

bool insert_after(Graph* graph, uint32_t from, uint32_t point)
{
    auto it = graph->find(from);
    if (it == graph->end() || it->second.empty() || from == point || graph->contains(point)) {
        return false;
    }
    const uint32_t next = it->second.front();
    it->second.front() = point;
    (*graph)[point] = {next};
    return true;
}

void drop_out(Graph* graph, uint32_t name)
{
    std::vector<uint32_t> own = links_of(*graph, name);
    const uint32_t next = own.empty() ? 0 : own.front();
    for (auto& entry : *graph) {
        if (entry.first == name) {
            continue;
        }
        std::vector<uint32_t>& links = entry.second;
        auto at = std::ranges::find(links, name);
        if (at == links.end()) {
            continue;
        }
        const bool already = (next != 0U) && std::ranges::find(links, next) != links.end();
        if ((next != 0U) && !already && next != entry.first) {
            *at = next;
        } else {
            links.erase(at);
        }
    }
    (*graph)[name] = {};
}

bool get_link(Graph* graph, uint32_t a, uint32_t b)
{
    if (a == b || closes_short_loop(*graph, a, b)) {
        return false;
    }
    // (only ends: a free next onto a free previous - a link into the middle of a chain would branch it)
    const bool b_first = !graph->contains(b) || is_first(*graph, b);
    if (is_last(*graph, a) && b_first) {
        (*graph)[a] = {b};
        if (!graph->contains(b)) {
            (*graph)[b] = {};
        }
        return true;
    }
    if (graph->contains(b) && is_last(*graph, b) && is_first(*graph, a)) {
        (*graph)[b] = {a};
        return true;
    }
    return false;
}

bool uncouple(Graph* graph, uint32_t name)
{
    auto it = graph->find(name);
    if (it == graph->end() || it->second.empty()) {
        return false;
    }
    it->second.erase(it->second.begin());
    return true;
}

std::vector<uint32_t> get_connected(const Graph& graph, uint32_t name)
{
    std::vector<uint32_t> found = {name};
    for (size_t i = 0; i < found.size(); ++i) {
        const uint32_t at = core::at(found, i);
        std::vector<uint32_t> near = links_of(graph, at);
        for (const uint32_t predecessor : predecessors(graph, at)) {
            near.push_back(predecessor);
        }
        for (const uint32_t count : near) {
            if (std::ranges::find(found, count) == found.end()) {
                found.push_back(count);
            }
        }
    }
    return found;
}

void reverse_chain(Graph* graph, uint32_t name)
{
    const std::vector<uint32_t> points = get_connected(*graph, name);
    std::vector<std::pair<uint32_t, uint32_t>> links;
    for (const uint32_t point : points) {
        for (const uint32_t next : links_of(*graph, point)) {
            links.emplace_back(point, next);
        }
        (*graph)[point] = {};
    }
    for (const auto& [from, to] : links) {
        std::vector<uint32_t>& turned = (*graph)[to];
        if (std::ranges::find(turned, from) == turned.end()) {
            turned.push_back(from);
        }
    }
}

bool join_link(Graph* graph, uint32_t a, uint32_t b)
{
    if (a == b || !graph->contains(a) || !graph->contains(b) || closes_short_loop(*graph, a, b)) {
        return false;
    }
    if (is_last(*graph, a) && is_first(*graph, b)) {
        (*graph)[a] = {b};
        return true;
    }
    if (is_last(*graph, b) && is_first(*graph, a)) {
        (*graph)[b] = {a};
        return true;
    }
    // (both ends facing the same way: `a`'s chain turned round - not when they are one chain's, which can't be)
    const bool both_last = is_last(*graph, a) && is_last(*graph, b);
    const bool both_first = is_first(*graph, a) && is_first(*graph, b);
    const std::vector<uint32_t> chain = get_connected(*graph, a);
    if ((!both_last && !both_first) || std::ranges::find(chain, b) != chain.end()) {
        return false;
    }
    reverse_chain(graph, a);
    if (both_last) {
        (*graph)[b] = {a}; // (a is first now)
    } else {
        (*graph)[a] = {b}; // (a is last now)
    }
    return true;
}

bool closes_short_loop(const Graph& graph, uint32_t from, uint32_t to)
{
    if (!graph.contains(from) || !graph.contains(to)) {
        return false;
    }
    const std::vector<uint32_t> chain = get_connected(graph, from);
    return std::ranges::find(chain, to) != chain.end() && chain.size() < kLoopMinPoints;
}

std::vector<uint32_t> chain_ends(const Graph& graph)
{
    std::set<uint32_t> linked_to;
    for (const auto& entry : graph) {
        for (const uint32_t next : entry.second) {
            if (next != entry.first) {
                linked_to.insert(next);
            }
        }
    }
    std::vector<uint32_t> ends;
    for (const auto& entry : graph) {
        if (entry.second.empty() || !linked_to.contains(entry.first)) {
            ends.push_back(entry.first);
        }
    }
    return ends;
}

bool redirect_links(std::vector<uint32_t>* links, uint32_t removed, uint32_t next)
{
    auto at = std::ranges::find(*links, removed);
    if (at == links->end()) {
        return false;
    }
    if (next != 0U && next != removed && std::ranges::find(*links, next) == links->end()) {
        *at = next;
    } else {
        links->erase(at);
    }
    std::erase(*links, removed); // (named twice: every one goes)
    return true;
}

std::vector<uint32_t> lone_points(const Graph& graph)
{
    std::set<uint32_t> linked_to;
    for (const auto& entry : graph) {
        linked_to.insert(entry.second.begin(), entry.second.end());
    }
    std::vector<uint32_t> lone;
    for (const auto& entry : graph) {
        const bool links_out = std::ranges::any_of(entry.second, [&](uint32_t next) { return next != entry.first; });
        if (!links_out && !linked_to.contains(entry.first)) {
            lone.push_back(entry.first);
        }
    }
    return lone;
}

std::vector<std::pair<uint32_t, uint32_t>> two_point_loops(const Graph& graph)
{
    std::vector<std::pair<uint32_t, uint32_t>> loops;
    for (const auto& entry : graph) {
        for (const uint32_t next : entry.second) {
            if (next <= entry.first) {
                continue; // (each pair once: from the smaller name)
            }
            const auto back = graph.find(next);
            if (back != graph.end() && std::ranges::find(back->second, entry.first) != back->second.end()) {
                loops.emplace_back(entry.first, next);
            }
        }
    }
    return loops;
}

std::vector<std::pair<uint32_t, uint32_t>> dangling_links(const Graph& links, const std::set<uint32_t>& known)
{
    std::vector<std::pair<uint32_t, uint32_t>> dangling;
    for (const auto& entry : links) {
        for (const uint32_t next : entry.second) {
            if (!known.contains(next)) {
                dangling.emplace_back(entry.first, next);
            }
        }
    }
    return dangling;
}

} // namespace frontend::level_editor::chains
