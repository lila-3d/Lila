#include "geo/PickFollower.h"

#include "core/Profile.h"
#include "geo/FoldEdges.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace lila::geo
{
namespace
{
/** A face as a flat outline, for telling which faces lie within it. */
struct Outline
{
    std::vector<glm::dvec3> corners;
    glm::dvec3 origin{0.0};
    glm::dvec3 normal{0.0};
    double flatness = 0.0; // how far a centre may be off the plane
    int drop = 2;          // axis the inside test projects along

    Outline(const Mesh& m, Index f, double tol) : origin(m.faceCentroid(f)), normal(m.faceNormal(f)), flatness(tol)
    {
        for (Index p : m.facePoints(f))
        {
            corners.push_back(m.position(p));
            flatness = std::max(flatness, std::abs(glm::dot(corners.back() - origin, normal)) + tol);
        }
        const glm::dvec3 n = glm::abs(normal);
        drop = n.x >= n.y && n.x >= n.z ? 0 : n.y >= n.z ? 1 : 2;
    }

    bool contains(const glm::dvec3& p) const
    {
        if (std::abs(glm::dot(p - origin, normal)) > flatness)
            return false;
        const int u = (drop + 1) % 3, v = (drop + 2) % 3;
        bool in = false;
        for (size_t i = 0, j = corners.size() - 1; i < corners.size(); j = i++)
        {
            const glm::dvec3 &a = corners[i], &b = corners[j];
            if ((a[v] > p[v]) != (b[v] > p[v]) && p[u] < (b[u] - a[u]) * (p[v] - a[v]) / (b[v] - a[v]) + a[u])
                in = !in;
        }
        return in;
    }
};

Index mapped(const std::vector<Index>& map, Index old) { return old < map.size() ? map[old] : kInvalid; }
} // namespace

/** What the edit made, by position along the mesh's longest axis, and the faces it gave other corners. */
struct PickFollower::Added
{
    int axis = 0;
    std::vector<std::pair<double, Index>> edges; // by midpoint
    std::vector<std::pair<double, Index>> faces; // by centroid
    std::vector<Index> reshaped;

    template <typename Fn>
    static void between(const std::vector<std::pair<double, Index>>& list, double lo, double hi, const Fn& fn)
    {
        for (auto it = std::lower_bound(list.begin(), list.end(), std::pair{lo, Index(0)}); it != list.end() && it->first <= hi; ++it)
            fn(it->second);
    }
};

PickFollower::PickFollower(const Mesh& before, const Mesh& after, const MeshRemap& remap)
    : mBefore(before), mAfter(after), mRemap(remap), mTol(std::max(1e-9, glm::length(before.bounds().size()) * 1e-6))
{
}

PickFollower::~PickFollower() = default;

const PickFollower::Added& PickFollower::added() const
{
    if (mAdded)
        return *mAdded;
    LILA_ZONE();

    mAdded = std::make_unique<Added>();
    const glm::dvec3 size = mAfter.bounds().size();
    mAdded->axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
    std::vector<uint8_t> edgeKept(mAfter.edgeCapacity(), 0), faceKept(mAfter.faceCapacity(), 0);
    for (Index e = 0; e < mBefore.edgeCapacity(); ++e)
        if (const Index to = mBefore.edgeValid(e) ? mapped(mRemap.edges, e) : kInvalid; to < edgeKept.size())
            edgeKept[to] = 1;
    for (Index f = 0; f < mBefore.faceCapacity(); ++f)
        if (const Index to = mBefore.faceValid(f) ? mapped(mRemap.faces, f) : kInvalid; to < faceKept.size())
        {
            faceKept[to] = 1;
            if (mAfter.faceValid(to) && mAfter.faceSize(to) != mBefore.faceSize(f))
                mAdded->reshaped.push_back(to);
        }
    for (Index e = 0; e < mAfter.edgeCapacity(); ++e)
        if (mAfter.edgeValid(e) && !edgeKept[e])
            mAdded->edges.push_back({(mAfter.position(mAfter.edgePoint(e, 0))[mAdded->axis] + mAfter.position(mAfter.edgePoint(e, 1))[mAdded->axis]) * 0.5, e});
    for (Index f = 0; f < mAfter.faceCapacity(); ++f)
        if (mAfter.faceValid(f) && !faceKept[f])
        {
            mAdded->faces.push_back({mAfter.faceCentroid(f)[mAdded->axis], f});
            mAdded->reshaped.push_back(f);
        }
    std::sort(mAdded->edges.begin(), mAdded->edges.end());
    std::sort(mAdded->faces.begin(), mAdded->faces.end());
    return *mAdded;
}

std::vector<Index> PickFollower::edge(Index old) const
{
    if (!mBefore.edgeValid(old))
        return {};
    const glm::dvec3 a = mBefore.position(mBefore.edgePoint(old, 0)), b = mBefore.position(mBefore.edgePoint(old, 1));
    const double length = glm::length(b - a);
    if (length <= mTol)
        return {};
    const glm::dvec3 dir = (b - a) / length;
    auto onEdge = [&](const glm::dvec3& p) {
        const double t = glm::dot(p - a, dir);
        return t >= -mTol && t <= length + mTol && glm::length(p - a - dir * t) <= mTol;
    };
    auto isPiece = [&](Index e) { return onEdge(mAfter.position(mAfter.edgePoint(e, 0))) && onEdge(mAfter.position(mAfter.edgePoint(e, 1))); };

    const Index e = mapped(mRemap.edges, old);
    const bool kept = e != kInvalid && mAfter.edgeValid(e);
    std::vector<Index> out;
    if (kept)
    {
        out.push_back(e);
        // Shortened in place by a split, unlike an edge that moved or was inset.
        const glm::dvec3 p = mAfter.position(mAfter.edgePoint(e, 0)), q = mAfter.position(mAfter.edgePoint(e, 1));
        const double ends = std::min({glm::length(p - a), glm::length(p - b), glm::length(q - a), glm::length(q - b)});
        if (!isPiece(e) || mAfter.edgeLength(e) >= length - mTol || ends > mTol)
            return out;
    }
    const Added& made = added();
    Added::between(made.edges, std::min(a[made.axis], b[made.axis]) - mTol, std::max(a[made.axis], b[made.axis]) + mTol, [&](Index n) {
        if (isPiece(n))
            out.push_back(n);
    });
    if (out.empty())
    {
        if (!mMatcher)
            mMatcher = std::make_unique<EdgeMatcher>(mAfter);
        if (const Index over = mMatcher->find(edgeRef(mBefore, old), false); over != kInvalid)
            out.push_back(over);
    }
    return out;
}

std::vector<Index> PickFollower::face(Index old) const
{
    if (!mBefore.faceValid(old))
        return {};
    const Outline was(mBefore, old, mTol);
    auto isPiece = [&](Index f) { return glm::dot(mAfter.faceNormal(f), was.normal) > 0.5 && was.contains(mAfter.faceCentroid(f)); };

    const Index f = mapped(mRemap.faces, old);
    const bool kept = f != kInvalid && mAfter.faceValid(f);
    std::vector<Index> out;
    if (kept)
    {
        out.push_back(f);
        if (!isPiece(f) || mAfter.faceArea(f) >= mBefore.faceArea(old) * (1.0 - 1e-6))
            return out;
        // A split leaves a corner where it was; an inset face has none, and its border isn't the pick.
        const std::vector<Index> points = mAfter.facePoints(f);
        if (std::ranges::none_of(points, [&](Index p) {
                return std::ranges::any_of(was.corners, [&](const glm::dvec3& c) { return glm::length(mAfter.position(p) - c) <= mTol; });
            }))
            return out;
    }
    const Added& made = added();
    double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
    for (const glm::dvec3& c : was.corners)
    {
        lo = std::min(lo, c[made.axis]);
        hi = std::max(hi, c[made.axis]);
    }
    Added::between(made.faces, lo - mTol, hi + mTol, [&](Index n) {
        if (isPiece(n))
            out.push_back(n);
    });
    // Dissolved into a neighbour: the face covering it now.
    if (out.empty())
        for (Index n : made.reshaped)
            if (glm::dot(mAfter.faceNormal(n), was.normal) > 0.5 && Outline(mAfter, n, mTol).contains(was.origin))
            {
                out.push_back(n);
                break;
            }
    return out;
}
} // namespace lila::geo
