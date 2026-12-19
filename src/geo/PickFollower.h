#pragma once

#include "core/Export.h"

#include "geo/Mesh.h"

#include <memory>
#include <vector>

namespace lila::geo
{
class EdgeMatcher;

/**
 * Where picked edges and faces went in an edit that was then compacted: the ones standing in their place, which is several
 * when the edit split them, and none when it deleted them. Keeps references to the meshes.
 */
class LILA_SCENE_API PickFollower
{
public:
    PickFollower(const Mesh& before, const Mesh& after, const MeshRemap& remap);
    ~PickFollower();
    PickFollower(const PickFollower&) = delete;
    PickFollower& operator=(const PickFollower&) = delete;

    /** Ids on the mesh after of what edge or face `old` of the mesh before became. */
    std::vector<Index> edge(Index old) const;
    std::vector<Index> face(Index old) const;

private:
    struct Added;
    const Added& added() const;

    const Mesh& mBefore;
    const Mesh& mAfter;
    const MeshRemap& mRemap;
    double mTol = 1e-6;
    mutable std::unique_ptr<Added> mAdded;
    mutable std::unique_ptr<EdgeMatcher> mMatcher;
};
} // namespace lila::geo
