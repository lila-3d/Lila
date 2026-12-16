#pragma once

#include "core/Export.h"

#include "geo/Mesh.h"

#include <functional>
#include <string_view>
#include <vector>

namespace lila::geo
{
/**
 * Pieces: one mesh shaded and modified as a whole, then split into parts a game shows and hides on their own (the top
 * half of a door in a top-down game, a character's head). Each face carries its piece in a face int layer; faces without
 * the layer are piece 0.
 */
namespace pieces
{
inline constexpr std::string_view kLayer = "piece";

/** The face's piece, 0 without the layer. */
LILA_SCENE_API int pieceOf(const Mesh& mesh, Index face);
/** The pieces the mesh's faces use, sorted. {0} for a mesh without the layer, empty for one without faces. */
LILA_SCENE_API std::vector<int> used(const Mesh& mesh);
/** Faces per piece id, indexed by id (ids past the largest used are absent). */
LILA_SCENE_API std::vector<size_t> faceCounts(const Mesh& mesh);
/** Sets the faces' piece, adding the layer when missing. */
LILA_SCENE_API void assign(Mesh& mesh, std::span<const Index> faces, int piece);

/** Edges between faces of different pieces. */
LILA_SCENE_API std::vector<Index> seamEdges(const Mesh& mesh);

struct SplitOptions
{
    /** Pieces whose open border along a seam gets a cap. */
    std::function<bool(int piece)> capped;
    /** Store MikkTSpace tangents from uv0, computed on the whole mesh, in the corner tangent layer. */
    bool tangents = false;
};

struct Piece
{
    int id = 0;
    Mesh mesh;
    /** The whole mesh's point each point of mesh came from. */
    std::vector<Index> source;
    /** Faces added to close the seam, at the end of mesh's faces. */
    Index capFaces = 0;
};

/**
 * Splits the mesh into one mesh per piece. Normals (and tangents when asked) are computed on the whole mesh first and
 * stored per corner, so the pieces shade as the whole did across every seam. A cap reuses the border points, so skin
 * weights and morph offsets carried through `source` follow it; it shades flat and maps its uvs by projection at the
 * texel density of the faces around it.
 */
LILA_SCENE_API std::vector<Piece> split(const Mesh& mesh, const SplitOptions& opts = {});

/** The pieces split and joined back as one mesh of disconnected parts, as a viewport shows them. hidden pieces are left out. */
LILA_SCENE_API Mesh splitJoined(const Mesh& mesh, const SplitOptions& opts, const std::function<bool(int piece)>& hidden = {});

/**
 * Moves the faces on the normal side of a plane into piece `above`, and faces of `above` behind it into `below`. With cut,
 * faces crossing the plane are cut along it first; without, they go by their centre. within (optional) limits the plane to the
 * points it accepts, such as a rectangle: faces whose centre it rejects stay as they are. Returns the faces left crossing it.
 */
LILA_SCENE_API size_t assignByPlane(Mesh& mesh, const glm::dvec3& origin, const glm::dvec3& normal, int above, int below, bool cut,
                                    double tolerance = 1e-3, const std::function<bool(const glm::dvec3&)>& within = {});

/**
 * Per point weight confining a morph to one piece: 1 on points only that piece's faces use, 0 on points of other pieces.
 * Seam points weigh 0 with lockSeam (1 without), and with lockSeam the weight ramps up over `rings` edge rings inside the
 * piece so the change doesn't step at the seam. Point capacity long.
 */
LILA_SCENE_API std::vector<float> scopeWeights(const Mesh& mesh, int piece, bool lockSeam, int rings);
} // namespace pieces
} // namespace lila::geo
