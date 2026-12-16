#pragma once

#include "core/Export.h"

#include "scene/Node.h"

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

namespace lila::scene
{
class Graph;

/**
 * Pieces: a mesh modified and shaded as one, exported as parts a game hides on their own (a door's top half under a
 * top-down camera, a character's head). Faces carry their piece in the geo::pieces layer; a piecesModifier, always last
 * in the stack, holds each piece's name and settings and shows the split in the viewport. Exporters split by the layer.
 */
namespace pieces
{
/** One piece's settings, its index the piece id. */
struct PieceInfo
{
    std::string name;
    /** Close its border along seams with a face. */
    bool cap = false;
    /** Gets the mesh's simple collision on export. */
    bool collision = true;
    /** Left out of the viewport to preview the game hiding it; exports keep it. */
    bool hidden = false;
};

struct LILA_SCENE_API PieceTable final : Data
{
    std::vector<PieceInfo> pieces;
    const char* kind() const override { return "pieceTable"; }
    json toJson() const override;
    static DataPtr fromJson(const json& j);
};

/** How exports write a mesh with pieces. */
enum class Layout : int64_t
{
    SeparateMeshes, // one mesh per piece, named <mesh>_<piece>
    Sections,       // one mesh, a material slot per piece and material (<material>_<piece>)
};

LILA_SCENE_API bool isPieces(const Node& n);
/**
 * Applying Pieces: the stack under it and its split (caps, a split plane's cut) become the base mesh, every piece kept,
 * hidden ones included. The modifier stays with its names and settings, so exports still write the pieces. Undoable.
 */
LILA_SCENE_API void commit(Graph& g, NodeId modifier);
/** The mesh's piecesModifier, or kNoNode. */
LILA_SCENE_API NodeId find(Graph& g, NodeId mesh);
/** The piece table of a piecesModifier, never null: missing entries are filled with default names. */
LILA_SCENE_API std::vector<PieceInfo> table(Graph& g, NodeId modifier, size_t atLeast = 0);
LILA_SCENE_API Layout layout(Graph& g, NodeId modifier);

/** A split plane a piecesModifier follows, in its mesh's object space: faces on the normal side go to piece above. */
struct PlaneSplit
{
    glm::dvec3 origin{0.0};
    glm::dvec3 normal{0.0, 1.0, 0.0};
    int above = 1;
    /** Mesh object space to the plane's own space, where a bounded plane spans x and z within half its width and length. */
    glm::dmat4 toPlane{1.0};
    double width = 0.0, length = 0.0;
    bool unbound = true;
    /** Whether a mesh-space point on the plane lies within its rectangle (always, unbound). */
    bool contains(const glm::dvec3& p) const
    {
        if (unbound)
            return true;
        const glm::dvec3 q = glm::dvec3(toPlane * glm::dvec4(p, 1.0));
        return std::abs(q.x) <= width * 0.5 && std::abs(q.z) <= length * 0.5;
    }
};
/** The modifier's split plane, from the current evaluation; nullopt when none is assigned. */
LILA_SCENE_API std::optional<PlaneSplit> planeSplit(Graph& g, NodeId modifier);
/** A piece's name ("Piece 3" for one without an entry). */
LILA_SCENE_API std::string pieceName(const std::vector<PieceInfo>& t, int piece);

LILA_SCENE_API void registerTypes();
/** splitPieces, piecesFromSelection, combineAsPieces, splitPlane, assignSplitPlane, editPiece, pieces. */
LILA_SCENE_API void registerCommands();
} // namespace pieces
} // namespace lila::scene
