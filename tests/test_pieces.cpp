#include <doctest/doctest.h>

#include "TestUtil.h"

#include "core/MainQueue.h"
#include "geo/Mesh.h"
#include "geo/Pieces.h"
#include "geo/Primitives.h"
#include "scene/Components.h"
#include "ops/Command.h"
#include "scene/Graph.h"
#include "scene/MeshNodes.h"
#include "scene/Modifiers.h"
#include "scene/Morphs.h"
#include "scene/Pieces.h"

#include <map>

using namespace lila;
using json = nlohmann::json;
using namespace testutil;

namespace
{
json args(std::initializer_list<json> a) { return {{"args", json(a)}}; }

geo::Mesh shownMesh(const std::string& name)
{
    g().evaluate();
    return *g().find(name)->as<scene::MeshPtr>(scene::MeshNode::kOutMesh);
}

bool closed(const geo::Mesh& m)
{
    for (geo::Index e = 0; e < m.edgeCapacity(); ++e)
        if (m.edgeValid(e) && m.edgeFaceCount(e) != 2)
            return false;
    return true;
}

/** Each point's averaged corner normal, by position, for comparing the two sides of a seam. */
std::map<std::tuple<long, long, long>, std::vector<glm::vec3>> normalsByPosition(const geo::Mesh& m)
{
    std::span<const glm::vec3> n = m.cornerAttrs().get<glm::vec3>(geo::attr::kNormal);
    std::map<std::tuple<long, long, long>, std::vector<glm::vec3>> out;
    for (geo::Index f = 0; f < m.faceCapacity(); ++f)
        if (m.faceValid(f))
            m.forEachFaceCorner(f, [&](geo::Index c) {
                const glm::dvec3 p = m.position(m.cornerPoint(c)) * 1000.0;
                out[{std::lround(p.x), std::lround(p.y), std::lround(p.z)}].push_back(n[c]);
            });
    return out;
}

/** A closed box from y0 to y1, or open at the bottom. */
std::string box(const std::string& name, double y0, double y1, bool openBottom)
{
    geo::Mesh m = geo::makeCube({.width = 100.0, .height = y1 - y0, .depth = 20.0});
    for (geo::Index p = 0; p < m.pointCapacity(); ++p)
        m.setPosition(p, m.position(p) + glm::dvec3(0.0, (y0 + y1) / 2, 0.0));
    if (openBottom)
    {
        for (geo::Index f = 0; f < m.faceCapacity(); ++f)
            if (m.faceValid(f) && m.faceNormal(f).y < -0.9)
                m.removeFace(f);
        m.compact();
    }
    scene::Node* n = g().createNode(*scene::types::find("mesh"), name, scene::kNoNode, false);
    g().setValue({n->id(), scene::MeshNode::kInMesh, -1}, scene::MeshPtr(std::make_shared<geo::Mesh>(std::move(m))));
    g().evaluate();
    return n->name();
}
} // namespace

TEST_CASE("pieces: a level split shades the seam as one and keeps the stack under it")
{
    run("newScene");
    const std::string s = run("polySphere", {{"name", "Ball"}, {"radius", 50.0}, {"subdivisionsAxis", 16}, {"subdivisionsHeight", 8}})[0];
    run("addModifier", {{"args", {s}}, {"kind", "weightedNormals"}});
    const int before = faces(s);
    const json r = run("splitPieces", {{"args", {s}}, {"by", "height"}, {"height", 0.0}});
    CHECK(r[0]["addedPoints"] == 0);
    const json info = run("pieces", args({s}));
    REQUIRE(info["pieces"].size() == 2);
    CHECK(info["pieces"][0]["name"] == "Bottom");
    CHECK(info["pieces"][1]["name"] == "Top");
    CHECK(info["pieces"][0]["faces"].get<int>() + info["pieces"][1]["faces"].get<int>() == before);
    CHECK(info["pieces"][0]["collision"] == true);
    CHECK(info["seamEdges"] == 16);

    // The viewport shows two shells, but each seam point shades the same on both sides.
    const geo::Mesh out = shownMesh(s);
    CHECK(out.numPoints() == scene::modifiers::cage(g(), id(s))->numPoints() + 16);
    size_t seamPoints = 0;
    for (const auto& [at, normals] : normalsByPosition(out))
        if (std::get<1>(at) == 0)
        {
            ++seamPoints;
            for (const glm::vec3& n : normals)
                CHECK(glm::length(n - normals.front()) < 1e-4f);
        }
    CHECK(seamPoints == 16);

    // New modifiers go under Pieces.
    run("addModifier", {{"args", {s}}, {"kind", "subdivision"}});
    const std::vector<scene::NodeId> stack = scene::modifiers::stack(g(), id(s));
    CHECK(scene::pieces::isPieces(*g().node(stack.back())));
    CHECK_THROWS(run("moveModifier", {{"args", {g().node(stack.back())->name()}}, {"by", -1}}));
}

TEST_CASE("pieces: caps close a piece and hiding previews the cutaway without touching exports")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Door"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}, {"subdivisionsY", 2}})[0];
    run("splitPieces", {{"args", {s}}, {"by", "height"}, {"height", 0.0}});
    run("editPiece", {{"args", {s}}, {"piece", "Bottom"}, {"cap", true}});
    geo::pieces::SplitOptions o;
    o.capped = [](int id) { return id == 0; };
    const std::vector<geo::pieces::Piece> parts = geo::pieces::split(*scene::modifiers::cage(g(), id(s)), o);
    REQUIRE(parts.size() == 2);
    CHECK(parts[0].capFaces == 1);
    CHECK(closed(parts[0].mesh));
    CHECK(!closed(parts[1].mesh));

    const int shown = shownMesh(s).numFaces();
    run("editPiece", {{"args", {s}}, {"piece", "Top"}, {"hidden", true}});
    CHECK(shownMesh(s).numFaces() < shown);
    CHECK(scene::modifiers::exportMesh(g(), id(s))->numFaces() == scene::modifiers::cage(g(), id(s))->numFaces());
    CHECK(scene::modifiers::shownUnlikeExport(g(), id(s)).empty());
}

TEST_CASE("pieces: selected faces become a piece")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Body"}, {"width", 100.0}, {"height", 100.0}, {"depth", 100.0}})[0];
    scene::components::select(id(s), scene::ComponentMode::Face, {0, 1});
    scene::components::setMode(scene::ComponentMode::Face);
    const json r = run("piecesFromSelection", {{"name", "Head"}});
    CHECK(r[0]["piece"] == "Head");
    const json info = run("pieces", args({s}));
    REQUIRE(info["pieces"].size() == 2);
    CHECK(info["pieces"][0]["name"] == "Bottom");
    CHECK(info["pieces"][1]["faces"] == 2);
}

TEST_CASE("pieces: combining split halves welds the seam and turns the inside cap into a cap setting")
{
    run("newScene");
    const std::string bottom = box("Door_Bottom", 0.0, 100.0, false);
    const std::string top = box("Door_Top", 100.0, 200.0, true);
    const int total = faces(bottom) + faces(top);
    const json r = run("combineAsPieces", args({bottom, top}));
    CHECK(r["parts"][0]["welded"] == 4);
    CHECK(r["parts"][0]["openBorderPoints"] == 0);
    CHECK(r["capFacesRemoved"] == 1);
    REQUIRE(g().find("Door"));
    const json info = run("pieces", args({"Door"}));
    REQUIRE(info["pieces"].size() == 2);
    CHECK(info["pieces"][0]["name"] == "Bottom");
    CHECK(info["pieces"][1]["name"] == "Top");
    CHECK(info["pieces"][0]["cap"] == true);
    CHECK(info["pieces"][1]["cap"] == false);
    CHECK(int(scene::modifiers::cage(g(), id("Door"))->numFaces()) == total - 1);
    CHECK(closed(*scene::modifiers::cage(g(), id("Door"))));
}

TEST_CASE("pieces: a morph scoped to one piece leaves the others and the seam still")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Char"}, {"width", 100.0}, {"height", 200.0}, {"depth", 100.0}, {"subdivisionsY", 4}})[0];
    run("splitPieces", {{"args", {s}}, {"by", "height"}, {"height", 0.0}, {"names", "Body,Head"}});
    const geo::Mesh base = *scene::modifiers::cage(g(), id(s));
    const scene::NodeId morph = scene::morphs::create(g(), id(s), "faces");
    auto d = std::make_shared<scene::MorphDeltas>();
    for (geo::Index p = 0; p < base.pointCapacity(); ++p)
        if (base.pointValid(p))
        {
            d->indices.push_back(p);
            d->deltas.push_back({0.0, 0.0, 10.0});
        }
    const scene::NodeId t = scene::morphs::addTarget(g(), morph, "Smile", d, 1.0);
    g().setValue({t, scene::morphs::kPiece, -1}, int64_t(1));
    g().setValue({t, scene::morphs::kSeamRings, -1}, int64_t(0));
    g().evaluate();
    const std::vector<float> w = geo::pieces::scopeWeights(base, 1, true, 0);
    const geo::Mesh moved = *scene::modifiers::exportMesh(g(), id(s));
    int still = 0, shifted = 0;
    for (geo::Index p = 0; p < base.pointCapacity(); ++p)
    {
        if (!base.pointValid(p))
            continue;
        const double dz = moved.position(p).z - base.position(p).z;
        const double y = base.position(p).y;
        if (y < 1e-6)
        {
            CHECK(std::abs(dz) < 1e-9); // the body and the seam
            ++still;
        }
        else
        {
            CHECK(std::abs(dz - 10.0) < 1e-9);
            CHECK(w[p] == 1.0f);
            ++shifted;
        }
    }
    CHECK(still > 0);
    CHECK(shifted > 0);

    // Exported targets carry the same scope.
    const std::vector<scene::morphs::Target> targets = scene::morphs::targets(g(), morph);
    REQUIRE(targets.size() == 1);
    for (size_t k = 0; k < targets[0].indices.size(); ++k)
        CHECK(base.position(targets[0].indices[k]).y > 1e-6);
}

TEST_CASE("pieces: seam rings fade a scoped morph in from the seam")
{
    geo::Mesh m = geo::Mesh();
    // A strip of quads along x: faces 0..3 piece 0, 4..7 piece 1.
    for (int i = 0; i <= 8; ++i)
    {
        m.addPoint({double(i), 0.0, 0.0});
        m.addPoint({double(i), 1.0, 0.0});
    }
    std::vector<geo::Index> body, head;
    for (int i = 0; i < 8; ++i)
    {
        const geo::Index f = m.addFace({geo::Index(2 * i), geo::Index(2 * i + 2), geo::Index(2 * i + 3), geo::Index(2 * i + 1)});
        (i < 4 ? body : head).push_back(f);
    }
    geo::pieces::assign(m, body, 0);
    geo::pieces::assign(m, head, 1);
    const std::vector<float> w = geo::pieces::scopeWeights(m, 1, true, 2);
    CHECK(w[0] == 0.0f);    // body
    CHECK(w[8] == 0.0f);    // seam at x=4
    CHECK(w[10] > 0.0f);    // first ring
    CHECK(w[10] < w[12]);   // second ring
    CHECK(w[12] < 1.0f);
    CHECK(w[14] == 1.0f);   // past the rings
    const std::vector<float> open = geo::pieces::scopeWeights(m, 1, false, 2);
    CHECK(open[8] == 1.0f);
    CHECK(open[10] == 1.0f);
}

TEST_CASE("pieces: split by selection and by a plane disc")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Box"}, {"width", 100.0}, {"height", 100.0}, {"depth", 100.0}})[0];
    scene::components::select(id(s), scene::ComponentMode::Face, {0});
    scene::components::setMode(scene::ComponentMode::Face);
    const json r = run("splitPieces", {{"names", "Body,Lid"}});
    CHECK(r[0]["piece"] == "Lid");
    CHECK(run("pieces", args({s}))["pieces"][0]["name"] == "Body");
    scene::components::setMode(scene::ComponentMode::Object);

    // A disc fitted to the cross-section at the origin cuts along the loop already there.
    run("newScene");
    const std::string a = run("polyCylinder", {{"name", "Legs"}, {"radius", 10.0}, {"height", 100.0}, {"subdivisionsHeight", 4}, {"caps", true}})[0];
    json plane = {{"origin", {0.0, 0.0, 0.0}}, {"normal", {0.0, 1.0, 0.0}}, {"radius", 0.0}};
    const json cut = run("splitPieces", {{"args", {a}}, {"by", "plane"}, {"planes", json::array({plane})}});
    CHECK(cut[0]["addedPoints"] == 0);
    const json info = run("pieces", args({a}));
    REQUIRE(info["pieces"].size() == 2);
    CHECK(info["pieces"][0]["name"] == "Bottom");
    CHECK(info["pieces"][1]["name"] == "Top");
    CHECK(info["pieces"][0]["faces"] == info["pieces"][1]["faces"]);
}

TEST_CASE("pieces: a split plane cuts its meshes live and moving it splits them again")
{
    run("newScene");
    const std::string a = run("polyCube", {{"name", "WallA"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}})[0];
    const std::string b = run("polyCube", {{"name", "WallB"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}})[0];
    run("setAttr", args({b + ".translateX", 200.0}));
    run("addModifier", {{"args", {a}}, {"kind", "weightedNormals"}});
    const std::string plane = run("splitPlane", {{"args", {a, b}}, {"height", 20.0}}).get<std::string>();
    for (const std::string& m : {a, b})
    {
        const json info = run("pieces", args({m}));
        CHECK(info["plane"] == plane);
        REQUIRE(info["pieces"].size() == 2);
        CHECK(info["pieces"][1]["name"] == "Top");
        // Two shells, cut at the plane's height.
        const geo::Mesh out = shownMesh(m);
        double lowTop = 1e9;
        for (geo::Index p = 0; p < out.pointCapacity(); ++p)
            if (out.pointValid(p) && out.position(p).y > 0.0)
                lowTop = std::min(lowTop, out.position(p).y);
        CHECK(std::abs(lowTop - 20.0) < 1e-6);
    }
    // Seam normals match on both sides of the live cut.
    for (const auto& [at, normals] : normalsByPosition(shownMesh(a)))
        if (std::abs(std::get<1>(at) - 20000) <= 1)
            for (const glm::vec3& n : normals)
                CHECK(glm::length(n - normals.front()) < 1e-4f);

    run("setAttr", args({plane + ".translateY", -50.0}));
    double lowTop = 1e9;
    const geo::Mesh moved = shownMesh(b);
    for (geo::Index p = 0; p < moved.pointCapacity(); ++p)
        if (moved.pointValid(p) && moved.position(p).y > -50.5)
            lowTop = std::min(lowTop, moved.position(p).y);
    CHECK(std::abs(lowTop + 50.0) < 1e-6);
    // The base mesh stays uncut.
    CHECK(scene::modifiers::cage(g(), id(b))->numFaces() == 6);

    // Moving the mesh keeps the cut at the plane's world height.
    run("setAttr", args({b + ".translateY", 40.0}));
    mainq::drain();
    lowTop = 1e9;
    const geo::Mesh lifted = shownMesh(b);
    for (geo::Index p = 0; p < lifted.pointCapacity(); ++p)
        if (lifted.pointValid(p) && lifted.position(p).y > -90.5)
            lowTop = std::min(lowTop, lifted.position(p).y);
    CHECK(std::abs(lowTop + 90.0) < 1e-6);

    run("assignSplitPlane", {{"args", {plane, b}}, {"remove", true}});
    CHECK(run("pieces", args({b}))["plane"].is_null());
    CHECK(shownMesh(b).numFaces() == 6);
}

TEST_CASE("pieces: a bounded split plane cuts only within its rectangle, an unbound one everywhere")
{
    run("newScene");
    const std::string near = run("polyCube", {{"name", "Near"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}})[0];
    const std::string far = run("polyCube", {{"name", "Far"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}})[0];
    run("setAttr", args({far + ".translateX", 1000.0}));
    const std::string plane = run("splitPlane", {{"args", {near}}, {"height", 0.0}}).get<std::string>();
    run("assignSplitPlane", args({plane, far}));
    CHECK(shownMesh(near).numFaces() == 10);
    CHECK(shownMesh(far).numFaces() == 6);
    run("setAttr", args({plane + ".unbound", true}));
    mainq::drain();
    CHECK(shownMesh(far).numFaces() == 10);
}

TEST_CASE("pieces: applying the stack keeps Pieces and bakes only what is under it")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Door"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}, {"subdivisionsY", 2}})[0];
    run("addModifier", {{"args", {s}}, {"kind", "subdivision"}});
    run("splitPieces", {{"args", {s}}, {"by", "height"}, {"height", 0.0}});
    run("editPiece", {{"args", {s}}, {"piece", "Bottom"}, {"cap", true}});
    const std::vector<scene::NodeId> before = scene::modifiers::stack(g(), id(s));
    run("applyModifier", args({g().node(before.back())->name()}));
    const std::vector<scene::NodeId> after = scene::modifiers::stack(g(), id(s));
    REQUIRE(after.size() == 1);
    CHECK(scene::pieces::isPieces(*g().node(after[0])));
    // The split is the base now: both pieces separate, the bottom's cap built in and switched off so it isn't made twice.
    const geo::Mesh base = *scene::modifiers::cage(g(), id(s));
    CHECK(base.numFaces() == 41);
    CHECK(geo::pieces::seamEdges(base).empty());
    const json info = run("pieces", args({s}));
    CHECK(info["pieces"][0]["cap"] == false);
    CHECK(info["pieces"][1]["name"] == "Top");
    CHECK(shownMesh(s).numFaces() == 41);
    run("bakeModifierStack", args({s}));
    CHECK(scene::pieces::isPieces(*g().node(scene::modifiers::stack(g(), id(s)).back())));
}

TEST_CASE("pieces: a split leaves no empty pieces, and every piece takes collision")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Box"}, {"width", 100.0}, {"height", 100.0}, {"depth", 100.0}})[0];
    scene::components::select(id(s), scene::ComponentMode::Face, {0, 1, 2, 3, 4, 5});
    scene::components::setMode(scene::ComponentMode::Face);
    run("splitPieces", {{"names", "Body,All"}});
    scene::components::select(id(s), scene::ComponentMode::Face, {0, 1});
    run("splitPieces", {{"names", ",Lid"}});
    scene::components::setMode(scene::ComponentMode::Object);
    const json info = run("pieces", args({s}));
    REQUIRE(info["pieces"].size() == 2);
    CHECK(info["pieces"][0]["faces"] == 4);
    CHECK(info["pieces"][1]["faces"] == 2);
    CHECK(info["pieces"][0]["collision"] == true);
    CHECK(info["pieces"][1]["collision"] == true);
}

TEST_CASE("pieces: caps close halves that meet without sharing edges")
{
    run("newScene");
    // One mesh of two unwelded shells, the bottom open at its top and the top open at its bottom.
    geo::Mesh m;
    for (int half = 0; half < 2; ++half)
    {
        geo::Mesh b = geo::makeCube({.width = 100.0, .height = 100.0, .depth = 20.0});
        for (geo::Index p = 0; p < b.pointCapacity(); ++p)
            b.setPosition(p, b.position(p) + glm::dvec3(0.0, half == 0 ? -50.0 : 50.0, 0.0));
        for (geo::Index f = 0; f < b.faceCapacity(); ++f)
            if (b.faceValid(f) && b.faceNormal(f).y * (half == 0 ? 1.0 : -1.0) > 0.9)
                b.removeFace(f);
        b.removeAllLoose();
        b.compact();
        m.append(b);
    }
    scene::Node* n = g().createNode(*scene::types::find("mesh"), "Halves", scene::kNoNode, false);
    g().setValue({n->id(), scene::MeshNode::kInMesh, -1}, scene::MeshPtr(std::make_shared<geo::Mesh>(std::move(m))));
    run("splitPieces", {{"args", {"Halves"}}, {"by", "height"}, {"height", 0.0}});
    run("editPiece", {{"args", {"Halves"}}, {"piece", "Bottom"}, {"cap", true}});
    geo::pieces::SplitOptions o;
    o.capped = [](int id) { return id == 0; };
    const std::vector<geo::pieces::Piece> parts = geo::pieces::split(*scene::modifiers::cage(g(), id("Halves")), o);
    REQUIRE(parts.size() == 2);
    CHECK(parts[0].capFaces == 1);
    CHECK(closed(parts[0].mesh));
}

TEST_CASE("pieces: splitting again after deleting the Pieces modifier gives two pieces")
{
    run("newScene");
    const std::string s = run("polyCube", {{"name", "Door"}, {"width", 100.0}, {"height", 200.0}, {"depth", 10.0}, {"subdivisionsY", 2}})[0];
    scene::components::select(id(s), scene::ComponentMode::Face, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    scene::components::setMode(scene::ComponentMode::Face);
    run("splitPieces");
    run("removeModifier", args({g().node(scene::pieces::find(g(), id(s)))->name()}));
    scene::components::select(id(s), scene::ComponentMode::Face, {0, 1});
    run("splitPieces");
    scene::components::setMode(scene::ComponentMode::Object);
    const json info = run("pieces", args({s}));
    REQUIRE(info["pieces"].size() == 2);
    CHECK(info["pieces"][0]["faces"] == 8);
    CHECK(info["pieces"][1]["faces"] == 2);
    CHECK(info["pieces"][0]["name"] == "Bottom");
    CHECK(info["pieces"][1]["name"] == "Top");
}
