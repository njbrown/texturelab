#include <QApplication>
#include <QtTest>

#include "graph/scene.h"

using namespace nodegraph;

// Ownership in the node graph: a node owns its ports, and a port only points
// back at its node, so dropping the last reference to a node frees it.
class TestNodeGraph : public QObject {
    Q_OBJECT

private slots:
    void nodeIsFreedWithItsPorts();
    void portKeptByAConnectionOutlivesItsNode();
    void removedConnectedNodesAreFreed();
};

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

QTEST_MAIN(TestNodeGraph)
#include "tst_nodegraph.moc"
