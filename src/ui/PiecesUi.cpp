#include "ui/PiecesUi.h"

#include "geo/Mesh.h"
#include "geo/Pieces.h"
#include "scene/Graph.h"
#include "scene/Modifiers.h"
#include "scene/Pieces.h"
#include "ui/Actions.h"
#include "ui/AttributeEditor.h"
#include "ui/Controls.h"
#include "ui/DrawOverrides.h"
#include "ui/Icons.h"
#include "ui/LevelToolkit.h"
#include "ui/Menus.h"
#include "ui/ModifierStack.h"
#include "ui/UiCommands.h"

#include <QCheckBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace lila::ui
{
namespace
{
using scene::Graph;
using scene::NodeId;

const std::vector<std::string> kKeywords = {"pieces", "cutaway", "top-down", "hide", "fade", "occlusion", "door", "wall", "head", "body",
                                            "split mesh", "modular", "seam", "cohesive"};

/**
 * The pieces of a piecesModifier as rows: visibility, name (double-click renames), cap, collision and face count. Rebuilds
 * when the modifier or the mesh under it changes.
 */
class PiecesSection : public QWidget
{
public:
    explicit PiecesSection(NodeId mod) : mMod(mod)
    {
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(0, 0, 0, 0);
        mGrid = new QWidget(this);
        v->addWidget(mGrid);
        mRebuild = new QTimer(this);
        mRebuild->setSingleShot(true);
        mRebuild->setInterval(0);
        connect(mRebuild, &QTimer::timeout, this, [this] { rebuild(); });
        mListener = Graph::current().addListener([this](scene::Change c, NodeId id) {
            if (c == scene::Change::Value || c == scene::Change::Connection)
                if (id == mMod || id == mMesh || id == mSource)
                    mRebuild->start();
        });
        rebuild();
    }
    ~PiecesSection() override { Graph::current().removeListener(mListener); }

private:
    void rebuild()
    {
        Graph& g = Graph::current();
        if (!g.node(mMod))
            return;
        mMesh = scene::modifiers::meshOf(g, mMod);
        mSource = mMesh != scene::kNoNode ? scene::modifiers::stackSource(g, mMesh) : scene::kNoNode;
        const scene::MeshPtr cage = mMesh != scene::kNoNode ? scene::modifiers::cage(g, mMesh) : nullptr;
        const std::vector<size_t> counts = cage ? geo::pieces::faceCounts(*cage) : std::vector<size_t>{};
        const std::vector<scene::pieces::PieceInfo> table = scene::pieces::table(g, mMod, counts.size());
        const std::string mesh = mMesh != scene::kNoNode ? g.node(mMesh)->path() : std::string();

        delete mGrid;
        mGrid = new QWidget(this);
        layout()->addWidget(mGrid);
        auto* grid = new QGridLayout(mGrid);
        grid->setContentsMargins(4, 0, 4, 4);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(2);
        json plane;
        if (auto src = g.source({mMod, g.node(mMod)->type().attrIndex("planeMatrix"), -1}); src && g.node(src->node))
            plane = g.node(src->node)->name();
        if (plane.is_string())
        {
            auto* l = new QLabel(QString::fromStdString("Split by " + plane.get<std::string>()), mGrid);
            l->setToolTip("A split plane cuts this mesh live. To stop it, select the plane and this mesh and click Unassign Selected on the plane.");
            controls::setRole(l, "dim");
            grid->addWidget(l, 0, 0, 1, 5);
            grid->setRowMinimumHeight(0, 0);
        }
        const int top = plane.is_string() ? 1 : 0;
        if (counts.size() < 2 && !plane.is_string())
        {
            auto* hint = new QLabel("One piece. Split it with Split Pieces or the Split Pieces Tool.", mGrid);
            hint->setWordWrap(true);
            controls::setRole(hint, "hint");
            grid->addWidget(hint, 0, 0);
            return;
        }
        int col = 1;
        for (const char* h : {"Piece", "Cap", "Collision", "Faces"})
        {
            auto* l = new QLabel(h, mGrid);
            controls::setRole(l, "dim");
            grid->addWidget(l, top, col++, std::string_view(h) == "Faces" ? Qt::AlignRight : Qt::AlignLeft);
        }
        auto edit = [mesh](int id, const char* flag, json value) {
            runUi("editPiece", {{"args", {mesh}}, {"piece", id}, {flag, std::move(value)}});
        };
        for (size_t i = 0; i < table.size(); ++i)
        {
            const int row = int(i) + 1 + top;
            const scene::pieces::PieceInfo& p = table[i];
            auto* eye = new QToolButton(mGrid);
            eye->setAutoRaise(true);
            eye->setCheckable(true);
            eye->setChecked(!p.hidden);
            eye->setIcon(icon(p.hidden ? "eye-off" : "eye"));
            eye->setToolTip("Show in the viewport. Hide it to preview the game hiding it. Exports keep it.");
            connect(eye, &QToolButton::toggled, this, [edit, i](bool on) { edit(int(i), "hidden", !on); });
            grid->addWidget(eye, row, 0);

            auto* name = new QLabel(QString::fromStdString(p.name), mGrid);
            name->setToolTip("Double-click to rename. Exports name the piece <mesh>_<piece>.");
            name->installEventFilter(this);
            name->setProperty("pieceId", int(i));
            name->setProperty("pieceName", QString::fromStdString(p.name));
            grid->addWidget(name, row, 1);

            auto* cap = new QCheckBox(mGrid);
            cap->setChecked(p.cap);
            cap->setToolTip("Close the piece's border along seams with a face, so it looks solid while the piece beside it is hidden.");
            connect(cap, &QCheckBox::toggled, this, [edit, i](bool on) { edit(int(i), "cap", on); });
            grid->addWidget(cap, row, 2);

            auto* coll = new QCheckBox(mGrid);
            coll->setChecked(p.collision);
            coll->setToolTip("Give this piece the mesh's simple collision on export.");
            connect(coll, &QCheckBox::toggled, this, [edit, i](bool on) { edit(int(i), "collision", on); });
            grid->addWidget(coll, row, 3);

            const bool byPlane = plane.is_string() && int64_t(i) == g.node(mMod)->as<int64_t>(g.node(mMod)->type().attrIndex("planeAbove"));
            auto* faces = new QLabel(byPlane ? QString("plane") : QString::number(i < counts.size() ? counts[i] : 0), mGrid);
            if (byPlane)
                faces->setToolTip("The split plane decides this piece's faces as it moves.");
            controls::setRole(faces, "dim");
            grid->addWidget(faces, row, 4, Qt::AlignRight);
        }
        grid->setColumnStretch(1, 1);
    }

    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (e->type() == QEvent::MouseButtonDblClick)
            if (auto* l = qobject_cast<QLabel*>(o))
            {
                const int id = l->property("pieceId").toInt();
                Graph& g = Graph::current();
                const std::string mesh = mMesh != scene::kNoNode && g.node(mMesh) ? g.node(mMesh)->path() : std::string();
                controls::editInPlace(l, l->property("pieceName").toString(), [mesh, id](const QString& text) {
                    runUi("editPiece", {{"args", {mesh}}, {"piece", id}, {"name", text.toStdString()}});
                });
                return true;
            }
        return QWidget::eventFilter(o, e);
    }

    NodeId mMod;
    NodeId mMesh = scene::kNoNode;
    NodeId mSource = scene::kNoNode;
    QWidget* mGrid = nullptr;
    QTimer* mRebuild = nullptr;
    int mListener = 0;
};
/** A split plane's rectangle in its local XZ, with a short line up its +Y to show the side that becomes the new piece. */
std::vector<glm::dvec3> planeCorners(const scene::Node& n, const glm::dmat4& world)
{
    const double w = n.as<double>(n.type().attrIndex("width")) * 0.5, l = n.as<double>(n.type().attrIndex("length")) * 0.5;
    std::vector<glm::dvec3> out;
    for (auto [x, z] : {std::pair{-w, -l}, {w, -l}, {w, l}, {-w, l}})
        out.push_back(glm::dvec3(world * glm::dvec4(x, 0.0, z, 1.0)));
    return out;
}

void drawSplitPlane(drawOverrides::DrawContext& c)
{
    const std::vector<glm::dvec3> q = planeCorners(c.node, c.world);
    for (size_t i = 0; i < 4; ++i)
    {
        c.frame.lines.push_back({q[i], c.color});
        c.frame.lines.push_back({q[(i + 1) % 4], c.color});
    }
    // Diagonals mark it as a plane rather than a curve, and the stub shows which side splits off.
    c.frame.lines.push_back({q[0], c.color});
    c.frame.lines.push_back({q[2], c.color});
    c.frame.lines.push_back({q[1], c.color});
    c.frame.lines.push_back({q[3], c.color});
    // Unbound: the centre lines run on well past the rectangle, as the cut does.
    // The selection itself, not the highlight: highlighting can be off in the display settings.
    const bool selected = Graph::current().isSelected(c.node.id()) || c.highlight == drawOverrides::Highlight::UnderSelected;
    if (selected && c.node.as<bool>(c.node.type().attrIndex("unbound")))
        for (int k = 0; k < 4; ++k)
        {
            const glm::dvec3 mid = (q[size_t(k)] + q[size_t((k + 1) % 4)]) * 0.5;
            const glm::dvec3 centre = glm::dvec3(c.world[3]);
            c.frame.lines.push_back({mid, c.color});
            c.frame.lines.push_back({centre + (mid - centre) * 25.0, c.color});
        }
    const glm::dvec3 centre = glm::dvec3(c.world[3]);
    const double l = std::min(c.node.as<double>(c.node.type().attrIndex("width")), c.node.as<double>(c.node.type().attrIndex("length"))) * 0.1;
    c.frame.lines.push_back({centre, c.color});
    c.frame.lines.push_back({glm::dvec3(c.world * glm::dvec4(0.0, l, 0.0, 1.0)), c.color});
}

std::optional<double> pickSplitPlane(const drawOverrides::PickContext& c)
{
    const std::vector<glm::dvec3> q = planeCorners(c.node, c.world);
    std::vector<QPointF> px;
    for (const glm::dvec3& p : q)
        if (auto at = c.view.project(p))
            px.push_back(*at);
    if (px.size() != 4)
        return std::nullopt;
    if (!c.click)
    {
        const QRectF box = QRectF(c.a, c.b).normalized();
        for (const QPointF& p : px)
            if (box.contains(p))
                return 0.0;
        return std::nullopt;
    }
    std::optional<double> best;
    auto edge = [&](QPointF p0, QPointF p1) {
        const QPointF d = p1 - p0;
        const double len2 = QPointF::dotProduct(d, d);
        const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(c.a - p0, d) / len2, 0.0, 1.0) : 0.0;
        const QPointF r = p0 + d * t - c.a;
        const double dist = std::hypot(r.x(), r.y());
        if (!best || dist < *best)
            best = dist;
    };
    for (size_t i = 0; i < 4; ++i)
        edge(px[i], px[(i + 1) % 4]);
    edge(px[0], px[2]);
    edge(px[1], px[3]);
    return best;
}

/** The meshes a split plane cuts, and buttons to assign or unassign the selected ones. */
QWidget* splitPlaneSection(NodeId plane)
{
    Graph& g = Graph::current();
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(4, 0, 4, 4);
    QStringList names;
    for (NodeId id : g.nodes())
        if (const scene::Node* n = g.node(id); n && scene::pieces::isPieces(*n))
            if (auto src = g.source({id, n->type().attrIndex("planeMatrix"), -1}); src && src->node == plane)
                if (const NodeId mesh = scene::modifiers::meshOf(g, id); mesh != scene::kNoNode)
                    names << QString::fromStdString(g.node(mesh)->name());
    auto* list = new QLabel(names.isEmpty() ? QString("No meshes. Select meshes and click Assign Selected.") : names.join(", "), w);
    list->setWordWrap(true);
    controls::setRole(list, names.isEmpty() ? "hint" : "dim");
    v->addWidget(list);
    auto* row = new QHBoxLayout;
    const std::string path = g.node(plane)->path();
    for (auto [label, remove] : {std::pair{"Assign Selected", false}, {"Unassign Selected", true}})
    {
        auto* b = new QToolButton(w);
        b->setText(label);
        b->setToolTip(remove ? "Stop the selected meshes following this plane." : "Split the selected meshes with this plane.");
        QObject::connect(b, &QToolButton::clicked, w, [path, remove] {
            json names = json::array({path});
            for (NodeId id : Graph::current().selection())
                if (const scene::Node* n = Graph::current().node(id); n && n->type().isA("mesh"))
                    names.push_back(n->path());
            runUi("assignSplitPlane", {{"args", names}, {"remove", remove}});
        });
        row->addWidget(b);
    }
    row->addStretch(1);
    v->addLayout(row);
    return w;
}
} // namespace

void registerPiecesUi()
{
    auto cmdAction = [](std::string id, std::string label, const char* command, const char* iconName, std::string doc, std::vector<std::string> extra = {}) {
        std::vector<std::string> keywords = kKeywords;
        keywords.insert(keywords.end(), extra.begin(), extra.end());
        actions::add({.id = std::move(id), .label = std::move(label), .category = "Mesh", .doc = std::move(doc),
                      .python = ops::toPython(command, json::object()), .command = command, .call = json::object(), .icon = iconName,
                      .keywords = std::move(keywords)});
    };
    cmdAction("mesh.splitPieces", "Split Pieces", "splitPieces", "layers-subtract",
              "Splits the selected meshes into pieces a game hides on their own, such as the top half of a door or a character's head. "
              "The option box picks the selected faces, a height or a plane. The pieces keep one modifier stack, so they bevel and shade as one.",
              {"split at height", "cut plane", "face set", "polygroup", "separate head"});
    cmdAction("mesh.combineAsPieces", "Combine as Pieces", "combineAsPieces", "layers-union",
              "Joins meshes split by hand (a door's halves, a head and a body) into one mesh with a piece each. Touching points weld, "
              "and the face closing a seam becomes that piece's cap.",
              {"merge halves", "join head body"});

    cmdAction("mesh.splitPlane", "Split Plane", "splitPlane", "square-half",
              "Makes a plane that splits the selected meshes live: their parts above it become a piece. Move the plane and they split "
              "again. One plane can cut every wall and door of a level at the same height.",
              {"cutaway plane", "level cut", "section plane"});
    cmdAction("mesh.assignSplitPlane", "Assign Split Plane", "assignSplitPlane", "square-half",
              "Makes the selected split plane cut the other selected meshes, live.", {"cutaway plane", "level cut"});

    menus::addItem({.menu = "Mesh", .action = "mesh.combineAsPieces", .after = "Mesh/mesh.combine"});
    menus::addItem({.menu = "Mesh", .action = "mesh.splitPieces", .after = "Mesh/mesh.separate"});
    menus::addItem({.menu = "Mesh", .action = "mesh.splitPiecesTool", .after = "Mesh/mesh.splitPieces"});
    menus::addItem({.menu = levelToolkit::kMenu, .action = "mesh.splitPieces", .before = levelToolkit::kDressSection});
    menus::addItem({.menu = levelToolkit::kMenu, .action = "mesh.splitPiecesTool", .before = levelToolkit::kDressSection});
    menus::addItem({.menu = "Mesh", .action = "mesh.splitPlane", .after = "Mesh/mesh.splitPiecesTool"});
    menus::addItem({.menu = "Mesh", .action = "mesh.assignSplitPlane", .after = "Mesh/mesh.splitPlane"});
    menus::addItem({.menu = levelToolkit::kMenu, .action = "mesh.splitPlane", .before = levelToolkit::kDressSection});
    menus::addItem({.menu = levelToolkit::kMenu, .action = "mesh.assignSplitPlane", .before = levelToolkit::kDressSection});

    levelToolkit::add({.id = "pieces",
                       .title = "Cutaway",
                       .items = {{"mesh.splitPiecesTool", "layers-subtract", "Split Pieces Tool"}, {"mesh.splitPieces", "layers-subtract", "Split Pieces"},
                                 {"mesh.splitPlane", "square-half", "Split Plane"}, {"mesh.assignSplitPlane", "square-half", "Assign Plane"},
                                 {"mesh.combineAsPieces", "layers-union", "Combine as Pieces"}},
                       .order = 60,
                       .docs = "pieces"});

    setModifierIcon("pieces", "layers-subtract");
    setModifierCategory("pieces", "Topology");
    attributeEditor::addSection("piecesModifier", "Pieces", [](NodeId id) -> QWidget* { return new PiecesSection(id); });
    attributeEditor::addSection("splitPlane", "Split Plane", splitPlaneSection);
    drawOverrides::add({.id = "lila.splitPlane", .nodeType = "splitPlane", .draw = drawSplitPlane, .pick = pickSplitPlane});
}
} // namespace lila::ui
