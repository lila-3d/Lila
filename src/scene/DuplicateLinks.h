#pragma once

#include "core/Export.h"

#include "scene/Plug.h"

#include <string_view>
#include <unordered_map>

namespace lila::scene
{
class Graph;
} // namespace lila::scene

/** What a duplicate does with the connections of its sources: keys, constraints, expressions and links to other objects. */
namespace lila::scene::duplicate
{
enum class Connections : uint8_t
{
    Copy,  // keys are copied; anything else driving a channel leaves its current value
    Share, // the copy is driven by whatever drives its source
    None,  // every driven channel keeps its current value
};

enum class Links : uint8_t
{
    Copies,    // a link between two objects duplicated together joins their copies
    Originals, // the copies stay linked to the objects their sources use
};

/** "copy", "share" or "none". Throws CommandError for anything else. */
LILA_SCENE_API Connections parseConnections(std::string_view s);
/** "copies" or "originals". Throws CommandError for anything else. */
LILA_SCENE_API Links parseLinks(std::string_view s);

using CopyMap = std::unordered_map<NodeId, NodeId>;

/** Gives node `to` the current value of every number, vector or string of `from` that something drives. */
void copyDrivenValues(Graph& g, NodeId from, NodeId to);

/**
 * Connects the copies once they are placed. nodes maps the duplicated objects to their copies, history the modifiers and
 * generators copied with them. Copied keys of a copy placed away from its source shift to go through where it stands.
 */
void connectCopies(Graph& g, const CopyMap& nodes, const CopyMap& history, Connections connections, Links links);

/** Shifts the translate, rotate and scale keys of copy, still those of source, by how far its channels now are from source's. */
LILA_SCENE_API void shiftKeysToPlacement(Graph& g, NodeId source, NodeId copy);
} // namespace lila::scene::duplicate
