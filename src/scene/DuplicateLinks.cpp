#include "scene/DuplicateLinks.h"

#include "core/Log.h"
#include "ops/Command.h"
#include "scene/Anim.h"
#include "scene/AnimLayer.h"
#include "scene/Graph.h"
#include "scene/MeshNodes.h"
#include "scene/RotationCurve.h"
#include "scene/Transform.h"

#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace lila::scene::duplicate
{
namespace
{
constexpr std::array kPlacement = {int(Transform::kTranslate), int(Transform::kRotate), int(Transform::kScale)};
using Channels = std::array<glm::dvec3, 3>;

bool isKeyNode(const Node& n) { return anim::isAnyCurve(n) || anim::isBlend(n); }

bool drivenByKeys(Graph& g, const PlugRef& src)
{
    const Node* n = g.node(src.node);
    return n && isKeyNode(*n);
}

void join(Graph& g, const PlugRef& src, const PlugRef& dst)
{
    try
    {
        g.connect(src, dst, true);
    }
    catch (const std::invalid_argument& e)
    {
        log::warn("duplicate: {} keeps its value, its connection can't be copied: {}", g.plugName(dst), e.what());
    }
}

/** Copies a curve or layer blend and the ones feeding it. Layers, and anything else feeding them, are shared. */
NodeId copyKeyNode(Graph& g, NodeId id, const std::string& name, CopyMap& made)
{
    if (const auto it = made.find(id); it != made.end())
        return it->second;
    const Node& from = *g.node(id);
    const NodeId to = g.createNode(from.type(), name, kNoNode, false)->id();
    made[id] = to;
    const auto& attrs = from.type().attrs;
    for (int i = 0; i < int(attrs.size()); ++i)
        if (!(attrs[i].flags & AttrInput) || !(attrs[i].flags & AttrStorable))
            continue;
        else if (attrs[i].flags & AttrArray)
            g.copyElements(id, to, i, false);
        else if (!(g.node(to)->value(i) == from.value(i)))
            g.setValue({to, i}, from.value(i));
    for (const auto& [dst, src] : g.incoming(id))
    {
        PlugRef driver = src;
        if (drivenByKeys(g, src))
            driver.node = copyKeyNode(g, src.node, name, made);
        join(g, driver, {to, dst.attr, dst.component, dst.element});
    }
    return to;
}

Channels channelsOf(Graph& g, NodeId id)
{
    Channels out;
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = std::get<glm::dvec3>(g.value({id, kPlacement[i], -1}));
    return out;
}

/** Applies value -> value * scale + add to every key. */
void remapKeys(Graph& g, NodeId curve, double scale, double add)
{
    anim::Curve c = anim::curveOf(*g.node(curve));
    auto turned = [scale](double degrees) { return glm::degrees(std::atan(std::tan(glm::radians(degrees)) * scale)); };
    for (anim::Key& k : c.keys)
    {
        k.value = k.value * scale + add;
        if (scale != 1.0)
        {
            k.inAngle = turned(k.inAngle);
            k.outAngle = turned(k.outAngle);
        }
    }
    anim::setCurve(g, curve, c);
}

/** Shifts one keyed channel from the value `was` to `now`. Under anim layers the base animation takes the shift. */
void shiftChannel(Graph& g, NodeId node, int attr, const glm::dvec3& was, const glm::dvec3& now)
{
    PlugRef base{node, attr, -1};
    const std::vector<NodeId> chain = anim::blendChain(g, base);
    if (!chain.empty())
        base = {chain.back(), anim::BlendNode::kInputA, -1};
    if (const auto whole = g.source(base); whole && anim::isRotationCurve(*g.node(whole->node)))
    {
        anim::RotationCurve rc = anim::rotationCurveOf(*g.node(whole->node));
        for (size_t i = 0; i < rc.keys.size(); ++i)
            rc.setEuler(i, rc.keys[i].euler + now - was);
        anim::setRotationCurve(g, whole->node, rc);
        return;
    }
    for (int c = 0; c < 3; ++c)
    {
        if (std::abs(now[c] - was[c]) < 1e-9)
            continue;
        const bool ratio = attr == Transform::kScale && std::abs(was[c]) > 1e-9;
        const double scale = ratio ? now[c] / was[c] : 1.0, add = ratio ? 0.0 : now[c] - was[c];
        const PlugRef plug{base.node, base.attr, c};
        if (const auto src = g.source(plug))
        {
            if (anim::isCurve(*g.node(src->node)))
                remapKeys(g, src->node, scale, add);
        }
        else if (!chain.empty() && !g.source(base))
            g.setValue(plug, std::get<double>(g.value(plug)) * scale + add);
    }
}

void shiftKeys(Graph& g, NodeId node, const Channels& was, const Channels& now)
{
    for (size_t i = 0; i < was.size(); ++i)
        if (glm::length(now[i] - was[i]) > 1e-9)
            shiftChannel(g, node, kPlacement[i], was[i], now[i]);
}
} // namespace

Connections parseConnections(std::string_view s)
{
    if (s == "copy")
        return Connections::Copy;
    if (s == "share")
        return Connections::Share;
    if (s == "none")
        return Connections::None;
    throw CommandError("duplicate: connections is copy, share or none");
}

Links parseLinks(std::string_view s)
{
    if (s == "copies")
        return Links::Copies;
    if (s == "originals")
        return Links::Originals;
    throw CommandError("duplicate: links is copies or originals");
}

void copyDrivenValues(Graph& g, NodeId from, NodeId to)
{
    for (const auto& [dst, src] : g.incoming(from))
    {
        const AttrDef& a = g.attr(dst);
        const bool plain = a.type != PlugType::Mesh && a.type != PlugType::Data && a.type != PlugType::Matrix;
        if (plain && dst.element < 0 && (a.flags & AttrStorable) && !(a.flags & (AttrInherits | AttrUnique)))
            g.setValue({to, dst.attr, -1}, g.value({from, dst.attr, -1}));
    }
}

void connectCopies(Graph& g, const CopyMap& nodes, const CopyMap& history, Connections connections, Links links)
{
    struct Placed
    {
        NodeId copy;
        Channels was, now;
    };
    std::vector<Placed> placed;
    if (connections == Connections::Copy)
        for (const auto& [from, to] : nodes)
            if (!g.incoming(from).empty() && g.node(from)->type().isA("transform"))
                placed.push_back({to, channelsOf(g, from), channelsOf(g, to)});

    const Graph::AllowLoops loops(g);
    CopyMap keys;
    for (const CopyMap* copies : {&nodes, &history})
        for (const auto& [from, to] : *copies)
            for (const auto& [dst, src] : g.incoming(from))
            {
                const PlugRef mine{to, dst.attr, dst.component, dst.element};
                const bool keyed = drivenByKeys(g, src);
                if (connections == Connections::Share)
                {
                    if (!g.node(src.node)->type().dag && g.attr(dst).type != PlugType::Mesh && !g.source(mine))
                        join(g, src, mine);
                }
                else if (!keyed)
                    continue;
                else if (connections == Connections::None)
                {
                    if (g.source(mine))
                        g.disconnect(mine);
                }
                else
                {
                    join(g, {copyKeyNode(g, src.node, anim::curveNameFor(g, mine), keys), src.attr, src.component}, mine);
                }
            }
    for (const Placed& p : placed)
        shiftKeys(g, p.copy, p.was, p.now);

    if (links == Links::Originals)
        return;
    for (const CopyMap* copies : {&nodes, &history, static_cast<const CopyMap*>(&keys)})
        for (const auto& [from, to] : *copies)
            for (const auto& [dst, src] : g.incoming(to))
            {
                const auto it = nodes.find(src.node);
                // An instance's mesh comes from its source, not from the copy of it.
                const bool instanced = dst.attr == MeshNode::kInMesh && g.node(to)->type().isA("mesh");
                if (it != nodes.end() && it->second != to && !instanced)
                    join(g, {it->second, src.attr, src.component}, dst);
            }
}

void shiftKeysToPlacement(Graph& g, NodeId source, NodeId copy)
{
    if (g.node(source) && g.node(copy) && g.node(copy)->type().isA("transform"))
        shiftKeys(g, copy, channelsOf(g, source), channelsOf(g, copy));
}
} // namespace lila::scene::duplicate
