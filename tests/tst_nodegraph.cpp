#include <QApplication>
#include <QtTest>

#include "graph/scene.h"
#include "nodegraph.h"

using namespace nodegraph;

// Ownership in the node graph: a node owns its ports, and a port only points
// back at its node, so dropping the last reference to a node frees it.
class TestNodeGraph : public QObject {
    Q_OBJECT

private slots:
    void nodeIsFreedWithItsPorts();
    void portKeptByAConnectionOutlivesItsNode();
    void removedConnectedNodesAreFreed();
    void showAllFitsABigGraph();
    void showAllLeavesASmallGraphAtFullSize();
    void showAllFollowsTheSizeOfAViewNotShownYet();
    void anotherSceneKeepsTheViewItIsGiven();
};

// A view on a scene with a node at each of two corners `across` apart.
static ScenePtr twoNodes(NodeGraph& view, qreal across)
{
    ScenePtr scene(new Scene());
    auto a = Node::create();
    auto b = Node::create();
    scene->addNode(a);
    scene->addNode(b);
    a->setPos(-1000, -500);
    b->setPos(-1000 + across, -500 + across / 2);
    view.setNodeGraphScene(scene);
    return scene;
}

static QRect onScreen(const NodeGraph& view, const ScenePtr& scene)
{
    return view.mapFromScene(scene->itemsBoundingRect()).boundingRect();
}

void TestNodeGraph::nodeIsFreedWithItsPorts()
{
    auto node = Node::create();
    node->addInPort("a");
    node->addOutPort("output");
    QCOMPARE(node->getInPortByName("a")->node.toStrongRef(), node);

    QWeakPointer<Node> weakNode = node;
    QWeakPointer<Port> weakPort = node->getInPortByName("a");
    node.clear();
    QVERIFY(weakNode.isNull());
    QVERIFY(weakPort.isNull());
}

void TestNodeGraph::portKeptByAConnectionOutlivesItsNode()
{
    auto node = Node::create();
    node->addOutPort("output");
    PortPtr port = node->getOutPortByName("output");
    QCOMPARE(port->parentItem(), node.data());

    node.clear();
    // Not deleted along with the node's item: it belongs to its pointers.
    QVERIFY(port->node.isNull());
    QCOMPARE(port->parentItem(), nullptr);
}

void TestNodeGraph::removedConnectedNodesAreFreed()
{
    QWeakPointer<Node> weakLeft, weakRight;
    QWeakPointer<Connection> weakCon;
    {
        ScenePtr scene(new Scene());
        auto left = Node::create();
        left->addOutPort("output");
        auto right = Node::create();
        right->addInPort("a");
        scene->addNode(left);
        scene->addNode(right);
        auto con = scene->connectNodes(left, "output", right, "a");
        QVERIFY(con);
        weakLeft = left;
        weakRight = right;
        weakCon = con;

        scene->removeNode(left);
        scene->removeNode(right);
    }
    QVERIFY(weakLeft.isNull());
    QVERIFY(weakRight.isNull());
    QVERIFY(weakCon.isNull());
}

void TestNodeGraph::showAllFitsABigGraph()
{
    NodeGraph view;
    view.resize(800, 600);
    auto scene = twoNodes(view, 6000);
    view.showAll();

    QVERIFY(view.transform().m11() < 1.0);
    QCOMPARE(view.transform().m11(), view.transform().m22());
    const QRect shown = onScreen(view, scene);
    QVERIFY2(view.viewport()->rect().contains(shown), "the whole graph is in view");
    // And not smaller than it has to be: it spans most of the view's width.
    QVERIFY(shown.width() > view.viewport()->width() * 0.8);
}

void TestNodeGraph::showAllLeavesASmallGraphAtFullSize()
{
    NodeGraph view;
    view.resize(800, 600);
    auto scene = twoNodes(view, 300);
    view.scale(0.25, 0.25); // wherever the last graph left it
    view.showAll();

    QCOMPARE(view.transform().m11(), 1.0);
    const QPoint middle = onScreen(view, scene).center();
    QVERIFY((middle - view.viewport()->rect().center()).manhattanLength() < 4);
}

void TestNodeGraph::showAllFollowsTheSizeOfAViewNotShownYet()
{
    // A graph opened before the window is laid out: the fit is made again at
    // the size the view is then given.
    NodeGraph view;
    view.resize(300, 200);
    auto scene = twoNodes(view, 6000);
    view.showAll();

    // What showing the window delivers: the view lays out its viewport, and
    // the viewport hears of its size.
    view.resize(1200, 800);
    QResizeEvent laidOut(QSize(1200, 800), QSize(300, 200));
    QCoreApplication::sendEvent(&view, &laidOut);
    QResizeEvent viewportLaidOut(view.viewport()->size(), QSize(300, 200));
    QCoreApplication::sendEvent(view.viewport(), &viewportLaidOut);

    QVERIFY(view.transform().m11() < 1.0);
    const QRect shown = onScreen(view, scene);
    QVERIFY(view.viewport()->rect().contains(shown));
    QVERIFY(shown.width() > view.viewport()->width() * 0.8);
}

void TestNodeGraph::anotherSceneKeepsTheViewItIsGiven()
{
    // Switching back to a texture restores where its view was. A fit still
    // waiting for the first paint (the graph was hidden) must not undo that.
    NodeGraph view;
    view.resize(300, 200);
    auto big = twoNodes(view, 6000);
    view.showAll();

    auto other = twoNodes(view, 6000);
    view.setTransform(QTransform::fromScale(0.5, 0.5));

    view.resize(1200, 800);
    QResizeEvent laidOut(QSize(1200, 800), QSize(300, 200));
    QCoreApplication::sendEvent(&view, &laidOut);
    QResizeEvent viewportLaidOut(view.viewport()->size(), QSize(300, 200));
    QCoreApplication::sendEvent(view.viewport(), &viewportLaidOut);
    QCOMPARE(view.transform().m11(), 0.5);
}

QTEST_MAIN(TestNodeGraph)
#include "tst_nodegraph.moc"
