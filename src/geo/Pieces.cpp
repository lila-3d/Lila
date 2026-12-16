#include "geo/Pieces.h"

#include "core/Profile.h"
#include "geo/Normals.h"
#include "geo/Ops.h"
#include "geo/Topology.h"

#include <algorithm>
#include <deque>
#include <map>
#include <tuple>
#include <set>

namespace lila::geo::pieces
{
namespace
{
constexpr std::string_view kSeamMark = "lila:pieceSeam";

/** A plane basis for projecting a cap: u and v perpendicular to n. */
void basis(const glm::dvec3& n, glm::dvec3& u, glm::dvec3& v)
{
    const glm::dvec3 a = std::abs(n.y) < 0.9 ? glm::dvec3(0, 1, 0) : glm::dvec3(1, 0, 0);
    u = glm::normalize(glm::cross(a, n));
    v = glm::cross(n, u);
}

/** UV units per cm on the faces of the given corners' points, 0 without uvs. */
double texelDensity(const Mesh& m, std::span<const Index> faces, std::string_view uvSet)
{
    std::span<const glm::vec2> uv = m.cornerAttrs().get<glm::vec2>(uvSet);
    if (uv.size() != m.cornerCapacity())
        return 0.0;
    double uvLen = 0.0, len = 0.0;
    for (Index f : faces)
        m.forEachFaceCorner(f, [&](Index c) {
            const Index n = m.cornerNext(c);
            uvLen += glm::length(glm::dvec2(uv[n] - uv[c]));
            len += glm::length(m.position(m.cornerPoint(n)) - m.position(m.cornerPoint(c)));
        });
    return len > 0.0 ? uvLen / len : 0.0;
}

/**
 * Open border edges whose two points both sit on the open border of another piece: halves modelled apart and never
 * welded, which meet without sharing edges. They count as seam for caps.
 */
std::vector<Index> touchingBorders(const Mesh& m)
{
    std::vector<Index> out;
    if (!m.faceAttrs().has(kLayer))
        return out;
    // The piece of each border point (or -2 when its faces belong to more than one).
    std::vector<int> pieceAt(m.pointCapacity(), -1);
    for (Index f = 0; f < m.faceCapacity(); ++f)
        if (m.faceValid(f))
            m.forEachFaceCorner(f, [&](Index c) {
                int& p = pieceAt[m.cornerPoint(c)];
                const int id = pieceOf(m, f);
                p = p == -1 ? id : p == id ? p : -2;
            });
    constexpr double kTol = 1e-3;
    struct Key
    {
        int64_t x, y, z;
        bool operator<(const Key& o) const { return std::tie(x, y, z) < std::tie(o.x, o.y, o.z); }
    };
    auto keyOf = [](const glm::dvec3& v) { return Key{std::llround(v.x / kTol), std::llround(v.y / kTol), std::llround(v.z / kTol)}; };
    std::map<Key, std::vector<Index>> border;
    for (Index p = 0; p < m.pointCapacity(); ++p)
        if (m.pointValid(p) && m.isBoundaryPoint(p))
            border[keyOf(m.position(p))].push_back(p);
    auto meetsOther = [&](Index p) {
        const Key k = keyOf(m.position(p));
        for (int64_t dx = -1; dx <= 1; ++dx)
            for (int64_t dy = -1; dy <= 1; ++dy)
                for (int64_t dz = -1; dz <= 1; ++dz)
                    if (auto it = border.find({k.x + dx, k.y + dy, k.z + dz}); it != border.end())
                        for (Index q : it->second)
                            if (q != p && pieceAt[q] != pieceAt[p] && glm::length(m.position(q) - m.position(p)) <= kTol)
                                return true;
        return false;
    };
    for (Index e = 0; e < m.edgeCapacity(); ++e)
        if (m.edgeValid(e) && m.isBoundaryEdge(e) && meetsOther(m.edgePoint(e, 0)) && meetsOther(m.edgePoint(e, 1)))
            out.push_back(e);
    return out;
}

/** Closes each loop of seam-marked border edges with one face, wound against the faces beside it. Returns faces added. */
Index addCaps(Mesh& m)
{
    std::span<const bool> marked = std::as_const(m).edgeAttrs().get<bool>(kSeamMark);
    if (marked.empty())
        return 0;
    const std::vector<bool> mark(marked.begin(), marked.end());
    std::vector<EdgePath> loops = boundaryLoops(m);
    Index added = 0;
    for (EdgePath& loop : loops)
    {
        if (!loop.closed || loop.points.size() < 3)
            continue;
        bool seam = true;
        for (Index e : loop.edges)
            seam = seam && e < mark.size() && mark[e];
        if (!seam)
            continue;
        const Index c0 = m.edgeCorner(loop.edges.front());
        const Index side = m.cornerFace(c0);
        // The cap runs each border edge the other way from the face beside it.
        const Index a = m.cornerPoint(c0), b = m.cornerNextPoint(c0);
        std::vector<Index> pts = loop.points;
        const size_t ia = size_t(std::find(pts.begin(), pts.end(), a) - pts.begin());
        if (pts[(ia + 1) % pts.size()] == b)
            std::reverse(pts.begin(), pts.end());
        std::vector<Index> sideFaces;
        for (Index e : loop.edges)
            if (Index c = m.edgeCorner(e); c != kInvalid)
                sideFaces.push_back(m.cornerFace(c));
        const double density = texelDensity(m, sideFaces, attr::uvName(0));
        const Index f = m.addFace(pts, side, {});
        if (f == kInvalid)
            continue;
        ++added;
        const glm::dvec3 n = m.faceNormal(f);
        if (std::span<glm::vec3> nrm = m.cornerAttrs().get<glm::vec3>(attr::kNormal); nrm.size() == m.cornerCapacity())
            m.forEachFaceCorner(f, [&](Index c) { nrm[c] = glm::vec3(n); });
        glm::dvec3 u, v;
        basis(n, u, v);
        if (std::span<glm::vec4> tan = m.cornerAttrs().get<glm::vec4>(attr::kTangent); tan.size() == m.cornerCapacity())
            m.forEachFaceCorner(f, [&](Index c) { tan[c] = glm::vec4(glm::vec3(u), 1.0f); });
        if (std::span<glm::vec2> uv = m.cornerAttrs().get<glm::vec2>(attr::uvName(0)); uv.size() == m.cornerCapacity())
        {
            const glm::dvec3 o = m.faceCentroid(f);
            const double s = density > 0.0 ? density : 0.01;
            m.forEachFaceCorner(f, [&](Index c) {
                const glm::dvec3 d = m.position(m.cornerPoint(c)) - o;
                uv[c] = glm::vec2(float(glm::dot(d, u) * s + 0.5), float(glm::dot(d, v) * s + 0.5));
            });
        }
        std::span<bool> hard = m.edgeAttrs().getOrAdd<bool>(attr::kHard);
        for (Index e : loop.edges)
            hard[e] = true;
    }
    return added;
}
} // namespace

int pieceOf(const Mesh& mesh, Index face)
{
    std::span<const int32_t> ids = mesh.faceAttrs().get<int32_t>(kLayer);
    return face < ids.size() ? int(ids[face]) : 0;
}

std::vector<int> used(const Mesh& mesh)
{
    std::set<int> ids;
    for (Index f = 0; f < mesh.faceCapacity(); ++f)
        if (mesh.faceValid(f))
            ids.insert(pieceOf(mesh, f));
    return {ids.begin(), ids.end()};
}

std::vector<size_t> faceCounts(const Mesh& mesh)
{
    std::vector<size_t> out;
    for (Index f = 0; f < mesh.faceCapacity(); ++f)
        if (mesh.faceValid(f))
        {
            const int p = std::max(0, pieceOf(mesh, f));
            if (size_t(p) >= out.size())
                out.resize(size_t(p) + 1, 0);
            ++out[size_t(p)];
        }
    return out;
}

void assign(Mesh& mesh, std::span<const Index> faces, int piece)
{
    std::span<int32_t> ids = mesh.faceAttrs().getOrAdd<int32_t>(kLayer);
    for (Index f : faces)
        if (f < ids.size())
            ids[f] = piece;
}

std::vector<Index> seamEdges(const Mesh& mesh)
{
    std::vector<Index> out;
    if (!mesh.faceAttrs().has(kLayer))
        return out;
    for (Index e = 0; e < mesh.edgeCapacity(); ++e)
    {
        if (!mesh.edgeValid(e))
            continue;
        int first = -1;
        bool differ = false;
        mesh.forEachEdgeCorner(e, [&](Index c) {
            const int p = pieceOf(mesh, mesh.cornerFace(c));
            if (first < 0)
                first = p;
            else if (p != first)
                differ = true;
        });
        if (differ)
            out.push_back(e);
    }
    return out;
}

std::vector<Piece> split(const Mesh& mesh, const SplitOptions& opts)
{
    LILA_ZONE();

    Mesh whole = mesh;
    if (std::as_const(whole).cornerAttrs().get<glm::vec3>(attr::kNormal).size() != whole.cornerCapacity())
        updateCornerNormals(whole);
    if (opts.tangents)
        updateTangents(whole);
    {
        std::span<bool> mark = whole.edgeAttrs().getOrAdd<bool>(kSeamMark);
        for (Index e : seamEdges(whole))
            mark[e] = true;
        for (Index e : touchingBorders(whole))
            mark[e] = true;
    }

    std::vector<Piece> out;
    for (int id : used(whole))
    {
        Piece p;
        p.id = id;
        p.mesh = whole;
        std::vector<Index> drop;
        for (Index f = 0; f < p.mesh.faceCapacity(); ++f)
            if (p.mesh.faceValid(f) && pieceOf(p.mesh, f) != id)
                drop.push_back(f);
        for (Index f : drop)
            p.mesh.removeFace(f);
        p.mesh.removeAllLoose();
        MeshRemap remap;
        p.mesh.compact(&remap);
        p.source.assign(p.mesh.pointCapacity(), kInvalid);
        for (Index old = 0; old < remap.points.size(); ++old)
            if (remap.points[old] != kInvalid)
                p.source[remap.points[old]] = old;
        if (opts.capped && opts.capped(id))
            p.capFaces = addCaps(p.mesh);
        p.mesh.edgeAttrs().remove(kSeamMark);
        out.push_back(std::move(p));
    }
    return out;
}

Mesh splitJoined(const Mesh& mesh, const SplitOptions& opts, const std::function<bool(int piece)>& hidden)
{
    Mesh out;
    bool first = true;
    for (Piece& p : split(mesh, opts))
    {
        if (hidden && hidden(p.id))
            continue;
        if (first)
            out = std::move(p.mesh);
        else
            out.append(p.mesh);
        first = false;
    }
    if (first)
    {
        out = mesh;
        out.clear();
    }
    return out;
}

size_t assignByPlane(Mesh& mesh, const glm::dvec3& origin, const glm::dvec3& normal, int above, int below, bool cut, double tolerance,
                     const std::function<bool(const glm::dvec3&)>& within)
{
    const glm::dvec3 n = glm::normalize(normal);
    if (cut)
        cutAlongPlane(mesh, origin, n, tolerance, within);
    std::span<int32_t> ids = mesh.faceAttrs().getOrAdd<int32_t>(kLayer);
    size_t crossing = 0;
    for (Index f = 0; f < mesh.faceCapacity(); ++f)
    {
        if (!mesh.faceValid(f))
            continue;
        double lo = 0.0, hi = 0.0;
        mesh.forEachFaceCorner(f, [&](Index c) {
            const double d = glm::dot(mesh.position(mesh.cornerPoint(c)) - origin, n);
            lo = std::min(lo, d);
            hi = std::max(hi, d);
        });
        const glm::dvec3 centre = mesh.faceCentroid(f);
        if (within && !within(centre - glm::dot(centre - origin, n) * n))
            continue;
        if (lo < -tolerance && hi > tolerance)
            ++crossing;
        if (glm::dot(centre - origin, n) > 0.0)
            ids[f] = above;
        else if (ids[f] == above)
            ids[f] = below;
    }
    return crossing;
}

std::vector<float> scopeWeights(const Mesh& mesh, int piece, bool lockSeam, int rings)
{
    const Index n = mesh.pointCapacity();
    std::vector<uint8_t> in(n, 0), other(n, 0);
    for (Index f = 0; f < mesh.faceCapacity(); ++f)
    {
        if (!mesh.faceValid(f))
            continue;
        const bool mine = pieceOf(mesh, f) == piece;
        mesh.forEachFaceCorner(f, [&](Index c) { (mine ? in : other)[mesh.cornerPoint(c)] = 1; });
    }
    std::vector<float> w(n, 0.0f);
    std::vector<int> ring(n, -1);
    std::deque<Index> queue;
    for (Index p = 0; p < n; ++p)
    {
        if (!in[p])
            continue;
        if (!other[p])
            w[p] = 1.0f;
        else if (lockSeam)
        {
            ring[p] = 0;
            queue.push_back(p);
        }
        else
            w[p] = 1.0f;
    }
    if (!lockSeam || rings <= 0)
        return w;
    while (!queue.empty())
    {
        const Index p = queue.front();
        queue.pop_front();
        if (ring[p] >= rings)
            continue;
        mesh.forEachPointEdge(p, [&](Index e) {
            const Index q = mesh.edgeOtherPoint(e, p);
            if (in[q] && !other[q] && ring[q] < 0)
            {
                ring[q] = ring[p] + 1;
                queue.push_back(q);
            }
        });
    }
    for (Index p = 0; p < n; ++p)
        if (ring[p] > 0)
        {
            const float t = float(ring[p]) / float(rings + 1);
            w[p] = t * t * (3.0f - 2.0f * t);
        }
    return w;
}
} // namespace lila::geo::pieces
