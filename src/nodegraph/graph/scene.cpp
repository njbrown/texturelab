#include "scene.h"
#include "comment.h"
#include "frame.h"
#include "nodetheme.h"
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QHash>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#include "rendersync.h"
#include <QPaintEngine>
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QUuid>

namespace nodegraph {

// Static member definitions for Node's OpenGL resources
QOpenGLShaderProgram* Node::shaderProgram = nullptr;
QOpenGLBuffer* Node::vbo = nullptr;
QOpenGLVertexArrayObject* Node::vao = nullptr; // unused: see currentVao()
bool Node::glInitialized = false;

void Node::initializeGL()
{
    if (glInitialized)
        return;

    QOpenGLContext* ctx = QOpenGLContext::currentContext();
    if (!ctx)
        return;

    // Create shader program
    shaderProgram = new QOpenGLShaderProgram();

    const char* vertexShaderSource = R"(
        #version 150
        in vec2 position;
        in vec2 texCoord;
        out vec2 vTexCoord;
        uniform mat4 projectionMatrix;
        void main() {
            gl_Position = projectionMatrix * vec4(position, 0.0, 1.0);
            vTexCoord = texCoord;
        }
    )";

    const char* fragmentShaderSource = R"(
        #version 150
        in vec2 vTexCoord;
        out vec4 fragColor;
        uniform sampler2D textureSampler;

        // A texture shown smaller than it is: average what each screen pixel
        // covers (up to 6 x 6 points of it) instead of picking one of its
        // pixels, which turns thin lines into dots. Shown at its own size or
        // larger it is drawn pixel for pixel.
        vec4 sampleShrunk(sampler2D tex, vec2 uv)
        {
            vec2 foot = fwidth(uv);
            vec2 n = clamp(ceil(foot * vec2(textureSize(tex, 0)) - 0.01), vec2(1.0), vec2(6.0));
            vec4 sum = vec4(0.0);
            for (float y = 0.5; y < n.y; y += 1.0)
                for (float x = 0.5; x < n.x; x += 1.0)
                    sum += texture(tex, uv + (vec2(x, y) / n - 0.5) * foot);
            return sum / (n.x * n.y);
        }
        void main() {
            // 8px checkerboard in screen space
            vec2 tile = floor(gl_FragCoord.xy / 8.0);
            float checker = mod(tile.x + tile.y, 2.0);
            vec3 bg = mix(vec3(0.753), vec3(0.502), checker);

            vec4 texColor = sampleShrunk(textureSampler, vTexCoord);
            fragColor = vec4(mix(bg, texColor.rgb, texColor.a), 1.0);
        }
    )";

    shaderProgram->addShaderFromSourceCode(QOpenGLShader::Vertex,
                                           vertexShaderSource);
    shaderProgram->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                           fragmentShaderSource);
    shaderProgram->link();

    // The VBO (and program) belong to the share group; VAOs don't, see
    // currentVao().
    vbo = new QOpenGLBuffer(QOpenGLBuffer::VertexBuffer);
    vbo->create();
    vbo->setUsagePattern(QOpenGLBuffer::DynamicDraw);

    glInitialized = true;
}

void Node::cleanupGL()
{
    if (!glInitialized)
        return;

    delete shaderProgram;
    shaderProgram = nullptr;

    if (vbo) {
        vbo->destroy();
        delete vbo;
        vbo = nullptr;
    }

    glInitialized = false;
}

// A VAO is a per-context object: floating the Graph dock gives the view a new
// context, where one made in the old context is invalid. The program and the
// VBO are shared (Qt::AA_ShareOpenGLContexts) and carry over.
static QOpenGLVertexArrayObject* currentVao()
{
    static QHash<QOpenGLContext*, QOpenGLVertexArrayObject*> vaos;
    QOpenGLContext* ctx = QOpenGLContext::currentContext();
    if (!ctx)
        return nullptr;
    if (auto* vao = vaos.value(ctx))
        return vao;
    auto* vao = new QOpenGLVertexArrayObject();
    if (!vao->create()) {
        delete vao;
        return nullptr;
    }
    vaos.insert(ctx, vao);
    // The VAO frees its GL object on this signal itself (connected first, in
    // create()); the wrapper goes after.
    QObject::connect(ctx, &QOpenGLContext::aboutToBeDestroyed, ctx, [ctx]() {
        delete vaos.take(ctx);
    });
    return vao;
}

Scene::Scene() : QGraphicsScene()
{
    this->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
}

ScenePtr Scene::create() { return ScenePtr(new Scene()); }

void Scene::addNode(NodePtr node)
{
    this->addItem(node.data());
    nodes[node->id()] = node;
}

ConnectionPtr Scene::connectNodes(NodePtr leftNode, QString leftOutputName,
                                  NodePtr rightNode, QString rightInputName)
{
    auto leftPort = leftNode->getOutPortByName(leftOutputName);
    auto rightPort = rightNode->getInPortByName(rightInputName);

    if (!leftPort || !rightPort)
        return ConnectionPtr(nullptr);

    // create new connection item from ports
    auto conn = new Connection();
    conn->startPort = leftPort;
    conn->endPort = rightPort;
    conn->updatePosFromPorts();
    conn->updatePathFromPositions();

    ConnectionPtr connPtr(conn);

    // also add them to the ports
    leftPort->addConnection(connPtr);
    rightPort->addConnection(connPtr);

    this->addItem(conn);

    return connPtr;
}

// .value() (not operator[]): a read-only lookup must never default-insert a
// null entry into the map, which paint/drag/label iteration would dereference.
NodePtr Scene::getNodeById(QString id) { return nodes.value(id); }

void Scene::addFrame(FramePtr frame)
{
    this->addItem(frame.data());
    frames[frame->id()] = frame;
}

FramePtr Scene::getFrameById(QString id) { return frames.value(id); }

void Scene::removeFrame(FramePtr frame)
{
    frame->hide();
    this->removeItem(frame.data());
    frames.remove(frame->id());
    frame->show();
}

void Scene::addComment(CommentPtr comment)
{
    this->addItem(comment.data());
    comments[comment->id()] = comment;
}

CommentPtr Scene::getCommentById(QString id) { return comments.value(id); }

void Scene::removeComment(CommentPtr comment)
{
    comment->hide();
    this->removeItem(comment.data());
    comments.remove(comment->id());
    comment->show();
}

void Scene::removeNode(NodePtr node)
{
    // gather connections
    QList<ConnectionPtr> cons;
    for (auto port : node->getInPorts()) {
        cons.append(port->connections);
    }

    for (auto port : node->getOutPorts()) {
        cons.append(port->connections);
    }

    // remove connections
    for (auto con : cons) {
        this->removeConnection(con);
    }

    // remove node
    node->hide(); // fix display cache issue
    this->removeItem(node.data());

    nodes.remove(node->id());

    // reshow here in case i forget when re-adding node for
    // undo-redo
    node->show();
}

void Scene::removeConnection(ConnectionPtr con)
{
    con->startPort->removeConnection(con);
    con->endPort->removeConnection(con);

    this->removeItem(con.data());
}

Scene::~Scene()
{
    // remove all items manually otherwise
    // smart point destructor of some items
    // will cause segfault when cleaning up
    auto items = this->items();
    for (auto item : items)
        this->removeItem(item);
}

Node::Node()
{
    // Generate unique ID for this node
    _id = QUuid::createUuid().toString();

    width = NODE_WIDTH;
    height = NODE_HEIGHT;
    isHovered = false;
    showingSocketNames = false;

    // Border colors are read from tokens at paint time (see Node::paint); these
    // members are kept only for any external callers.
    defaultBorderColor = ntColor(Tokens::NodeBorder);
    highlightBorderColor = ntColor(Tokens::NodeBorderHover);
    selectedBorderColor = ntColor(Tokens::NodeBorderSelect);

    setCacheMode(QGraphicsItem::NoCache);

    setFlag(QGraphicsItem::ItemIsMovable, true);
    setFlag(QGraphicsItem::ItemIsFocusable, true);
    setFlag(QGraphicsItem::ItemIsSelectable, true);
    setFlag(QGraphicsItem::ItemSendsScenePositionChanges, true);

    setCursor(Qt::ClosedHandCursor);

    text = new QGraphicsTextItem(this);
    text->setFlag(QGraphicsItem::ItemIsFocusable, false);
    text->setFlag(QGraphicsItem::ItemIsSelectable, false);

    text->setPos(0, 0);
    text->setTextWidth(100);
    text->setDefaultTextColor(ntColor(Tokens::NodeTitle));
    text->setZValue(5);

    // center title
    setName("Title");

    text->document()->setDocumentMargin(2);

    QFont font = text->font();
    font.setWeight(QFont::Bold);
    font.setPixelSize(12);
    text->setFont(font);

    channelText = new QGraphicsTextItem(this);
    channelText->setFlag(QGraphicsItem::ItemIsFocusable, false);
    channelText->setFlag(QGraphicsItem::ItemIsSelectable, false);
    channelText->setDefaultTextColor(ntColor(Tokens::NodeChannel));
    channelText->setZValue(5);
    channelText->hide();
    QFont chFont = channelText->font();
    chFont.setPixelSize(12);
    channelText->setFont(chFont);

    setAcceptHoverEvents(true);
    // setAcceptDrops(true);
}

NodePtr Node::create() { return NodePtr(new Node()); }

void Node::setShowSocketNames(bool show)
{
    if (showingSocketNames == show)
        return;
    showingSocketNames = show;
    update();
}

void Node::setCenter(float x, float y)
{
    setPos(x - NODE_WIDTH / 2.0f, y - NODE_HEIGHT / 2.0f);
}

QPointF Node::getCenter() const
{
    return QPointF(pos().x() + NODE_WIDTH / 2.0f,
                   pos().y() + NODE_HEIGHT / 2.0f);
}

void Node::setName(QString name)
{
    this->name = name;
    text->setPlainText(name);

    QTextBlockFormat format;
    format.setAlignment(Qt::AlignCenter);
    QTextCursor cursor = text->textCursor();
    cursor.select(QTextCursor::Document);
    cursor.mergeBlockFormat(format);
    cursor.clearSelection();
    text->setTextCursor(cursor);
}

void Node::setThumbnail(const QPixmap& pixmap)
{
    this->thumbnail = pixmap;
    this->update();
}

void Node::setChannel(QString ch)
{
    this->channel = ch;
    if (ch.isEmpty()) {
        channelText->hide();
    }
    else {
        channelText->setPlainText(ch.toUpper());
        QFontMetrics fm(channelText->font());
        int textW = fm.horizontalAdvance(ch.toUpper());
        channelText->setPos((width - textW) / 2.0, -20);
        channelText->show();
    }
}

const QVector<PortPtr> Node::getInPorts() const { return inPorts; }

const QVector<PortPtr> Node::getOutPorts() const { return outPorts; }

void Node::layoutPorts(QVector<PortPtr>& ports, int x)
{
    if (ports.isEmpty())
        return;
    // top and bottom padding for sockets
    const int pad = ports.count() < 5 ? 10 : 0;
    int incr = (this->height - pad * 2) / ports.count();
    int mid = incr / 2.0;
    int i = 0;
    for (auto& port : ports) {
        int y = pad + i * incr + mid;
        port->setCenter(x, y);
        i++;
    }
}

void Node::addInPort(QString name, const QString& label)
{
    PortPtr port(new Port(this));
    port->name = name;
    port->label = label;
    port->portType = PortType::In;
    port->node = this->sharedFromThis();
    inPorts.append(port);
    layoutPorts(inPorts, 0);
}

void Node::setInPorts(const QList<PortSpec>& specs)
{
    QVector<PortPtr> ports;
    for (const auto& spec : specs) {
        PortPtr port = getInPortByName(spec.name);
        if (!port) {
            port = PortPtr(new Port(this));
            port->name = spec.name;
            port->portType = PortType::In;
            port->node = this->sharedFromThis();
        }
        port->label = spec.label;
        port->missing = spec.missing;
        port->update();
        ports.append(port);
    }
    for (const auto& port : std::as_const(inPorts)) {
        if (ports.contains(port))
            continue;
        if (auto* s = dynamic_cast<Scene*>(scene()))
            for (const auto& con : QVector<ConnectionPtr>(port->connections))
                s->removeConnection(con);
        port->setParentItem(nullptr);
        if (port->scene())
            port->scene()->removeItem(port.data());
    }
    inPorts = ports;
    layoutPorts(inPorts, 0);
    update();
}

void Node::setOutPorts(const QList<PortSpec>& specs)
{
    QVector<PortPtr> ports;
    for (const auto& spec : specs) {
        PortPtr port = getOutPortByName(spec.name);
        if (!port) {
            port = PortPtr(new Port(this));
            port->name = spec.name;
            port->portType = PortType::Out;
            port->node = this->sharedFromThis();
        }
        port->label = spec.label;
        port->missing = spec.missing;
        port->update();
        ports.append(port);
    }
    for (const auto& port : std::as_const(outPorts)) {
        if (ports.contains(port))
            continue;
        if (auto* s = dynamic_cast<Scene*>(scene()))
            for (const auto& con : QVector<ConnectionPtr>(port->connections))
                s->removeConnection(con);
        port->setParentItem(nullptr);
        if (port->scene())
            port->scene()->removeItem(port.data());
    }
    outPorts = ports;
    layoutPorts(outPorts, width);
    update();
}

void Node::setBadge(const QString& text, bool error)
{
    badge = text;
    badgeError = error;
    update();
}

void Node::addOutPort(QString name)
{
    PortPtr port(new Port(this));
    port->name = name;
    port->portType = PortType::Out;
    port->node = this->sharedFromThis();
    outPorts.append(port);
    layoutPorts(outPorts, width);
}

PortPtr Node::getPortById(QString id)
{
    for (auto port : inPorts) {
        if (port->id() == id)
            return port;
    }

    for (auto port : outPorts) {
        if (port->id() == id)
            return port;
    }

    return PortPtr(nullptr);
}

PortPtr Node::getInPortByName(QString name)
{
    for (auto port : inPorts) {
        if (port->name == name)
            return port;
    }

    return PortPtr(nullptr);
}

PortPtr Node::getOutPortByName(QString name)
{
    for (auto port : outPorts) {
        if (port->name == name)
            return port;
    }

    return PortPtr(nullptr);
}

QRectF Node::boundingRect() const { return QRectF(0, 0, 100, 100); }

// void Node::mouseMoveEvent(QGraphicsSceneMouseEvent *event)
// {
//     QGraphicsObject::mouseMoveEvent(event);
// }

void Node::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
    // if (event->button() == Qt::LeftButton) {
    //     emit selected(sharedFromThis());
    // }

    QGraphicsObject::mouseReleaseEvent(event);
}

void Node::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
    this->text->hide();
    this->isHovered = true;
    QGraphicsObject::hoverEnterEvent(event);
}

void Node::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
    this->text->show();
    this->isHovered = false;
    QGraphicsObject::hoverLeaveEvent(event);
}

void Node::paint(QPainter* painter, QStyleOptionGraphicsItem const* option,
                 QWidget* widget)
{
    const int titleHeight = 20;
    const int nodeWidth = width;
    const int nodeHeight = height;
    const int titleRadius = 4;

    // // https://doc.qt.io/qt-5/qpainter.html#beginNativePainting
    // https://github.com/liff-engineer/WeeklyARTS/blob/d8605aa3bfb2641d2a13621262024a1edff7b661/2018_9_4/Mixin2D%263DinQt.md
    auto type = painter->paintEngine()->type();
    if (type != QPaintEngine::OpenGL && type != QPaintEngine::OpenGL2) {
        qWarning() << "Paint engine needs to be OPENGL!";
        // return;
    }

    auto rect = boundingRect();

    QColor borderColor;
    if (isSelected())
        borderColor = ntColor(Tokens::NodeBorderSelect);
    else if (isHovered)
        borderColor = ntColor(Tokens::NodeBorderHover);
    else
        borderColor = ntColor(Tokens::NodeBorder);

    // not really needed
    // painter->setClipRect(option->exposedRect);

    // smooth rendering
    // painter->setRenderHint(QPainter::Antialiasing);
    // painter->setRenderHint(QPainter::TextAntialiasing);

    // title tab
    // QPainterPath titlePath;
    // titlePath.setFillRule(Qt::WindingFill);
    // titlePath.addRect(0, 10, width, titleHeight - 10);
    // titlePath.addRoundedRect(0, 0, nodeWidth, titleHeight, titleRadius,
    // titleRadius); painter->fillPath(titlePath, QBrush(QColor(255, 255,
    // 255)));

    // // draw text node seperator
    // QPainterPath block;
    // block.setFillRule(Qt::WindingFill);
    // block.addRect(0, titleHeight, nodeWidth, 3);
    // painter->fillPath(block, QBrush(QColor(30, 30, 30, 160)));

    // QPen pen(QColor(00, 00, 00, 250), .5);
    // QPen pen(borderColor, .5);
    // painter->setPen(pen);

    // background
    QPainterPath bgPath;
    bgPath.setFillRule(Qt::WindingFill);
    bgPath.addRoundedRect(0, 0, nodeWidth, nodeHeight, titleRadius,
                          titleRadius);
    painter->fillPath(bgPath, QBrush(ntColor(Tokens::NodeBg)));

    if (!thumbnail.isNull()) {
        // Checkerboard background for alpha-transparent thumbnails.
        // (Built once and cached, so it reflects the theme at first draw.)
        static QPixmap checkerTile;
        if (checkerTile.isNull()) {
            checkerTile = QPixmap(16, 16);
            checkerTile.fill(ntColor(Tokens::CheckerA));
            QPainter cp(&checkerTile);
            cp.fillRect(0, 0, 8, 8, ntColor(Tokens::CheckerB));
            cp.fillRect(8, 8, 8, 8, ntColor(Tokens::CheckerB));
        }
        painter->fillRect(QRect(0, 0, nodeWidth, nodeHeight),
                          QBrush(checkerTile));
        painter->drawPixmap(QRect(0, 0, nodeWidth, nodeHeight), thumbnail);
    }

    // thumbnail as texture
    if (texId != 0) {
        // // https://doc.qt.io/qt-5/qpainter.html#beginNativePainting
        painter->beginNativePainting();

        // Initialize OpenGL resources if needed
        initializeGL();

        QOpenGLVertexArrayObject* vao = glInitialized ? currentVao() : nullptr;
        if (glInitialized && shaderProgram && vao && vbo) {
            QOpenGLFunctions* f = QOpenGLContext::currentContext()->functions();
            // Make this context wait for the render worker's latest
            // commands before sampling what it wrote (see rendersync.h).
            rendersync::waitOnCurrentContext();

            // Get the current viewport and create orthographic projection
            GLint viewport[4];
            f->glGetIntegerv(GL_VIEWPORT, viewport);

            // Create orthographic projection matrix
            QTransform transform = painter->combinedTransform();
            QMatrix4x4 projectionMatrix;
            projectionMatrix.ortho(0, viewport[2], viewport[3], 0, -1, 1);

            // Build vertex data - transform scene coordinates to device
            // coordinates
            QPointF p0 = transform.map(QPointF(0, 0));
            QPointF p1 = transform.map(QPointF(100, 0));
            QPointF p2 = transform.map(QPointF(100, 100));
            QPointF p3 = transform.map(QPointF(0, 100));

            // Two triangles for a quad: position (x,y) + texcoord (u,v)
            GLfloat vertices[] = {
                // Triangle 1
                (GLfloat)p0.x(),
                (GLfloat)p0.y(),
                0.0f,
                1.0f,
                (GLfloat)p1.x(),
                (GLfloat)p1.y(),
                1.0f,
                1.0f,
                (GLfloat)p2.x(),
                (GLfloat)p2.y(),
                1.0f,
                0.0f,
                // Triangle 2
                (GLfloat)p0.x(),
                (GLfloat)p0.y(),
                0.0f,
                1.0f,
                (GLfloat)p2.x(),
                (GLfloat)p2.y(),
                1.0f,
                0.0f,
                (GLfloat)p3.x(),
                (GLfloat)p3.y(),
                0.0f,
                0.0f,
            };

            // Setup state
            f->glDisable(GL_BLEND);
            f->glDisable(GL_DEPTH_TEST);

            // Bind shader
            shaderProgram->bind();
            shaderProgram->setUniformValue("projectionMatrix",
                                           projectionMatrix);
            shaderProgram->setUniformValue("textureSampler", 0);

            // Bind texture
            f->glActiveTexture(GL_TEXTURE0);
            f->glBindTexture(GL_TEXTURE_2D, texId);

            // Setup VAO and VBO
            vao->bind();
            vbo->bind();
            vbo->allocate(vertices, sizeof(vertices));

            // Setup vertex attributes
            int positionLoc = shaderProgram->attributeLocation("position");
            int texCoordLoc = shaderProgram->attributeLocation("texCoord");

            shaderProgram->enableAttributeArray(positionLoc);
            shaderProgram->enableAttributeArray(texCoordLoc);
            shaderProgram->setAttributeBuffer(positionLoc, GL_FLOAT, 0, 2,
                                              4 * sizeof(GLfloat));
            shaderProgram->setAttributeBuffer(texCoordLoc, GL_FLOAT,
                                              2 * sizeof(GLfloat), 2,
                                              4 * sizeof(GLfloat));

            // Draw
            f->glDrawArrays(GL_TRIANGLES, 0, 6);

            // Cleanup
            shaderProgram->disableAttributeArray(positionLoc);
            shaderProgram->disableAttributeArray(texCoordLoc);
            vbo->release();
            vao->release();
            shaderProgram->release();

            f->glEnable(GL_BLEND);
        }

        painter->endNativePainting();
    }

    // draw highlight

    // top bar for text
    if (!isHovered) {
        QPainterPath bgPath;
        bgPath.setFillRule(Qt::WindingFill);
        bgPath.addRoundedRect(0, 0, nodeWidth, 18, titleRadius, titleRadius);
        painter->fillPath(bgPath, QBrush(ntColor(Tokens::NodeBorder)));

        text->paint(painter, option, widget);
    }

    // draw border
    painter->setPen(QPen(borderColor, 3));
    painter->drawRoundedRect(rect, titleRadius, titleRadius);

    if (!badge.isEmpty()) {
        painter->save();
        QFont badgeFont = painter->font();
        badgeFont.setPixelSize(10);
        badgeFont.setBold(true);
        painter->setFont(badgeFont);
        QFontMetrics bfm(badgeFont);
        const int bw = bfm.horizontalAdvance(badge) + 6;
        QRectF badgeRect(rect.right() - bw - 3, rect.bottom() - 17, bw, 14);
        painter->setPen(Qt::NoPen);
        painter->setBrush(badgeError ? ntColor(Tokens::DiagError, 230)
                                     : ntColor(Tokens::NodeBorder, 200));
        painter->drawRoundedRect(badgeRect, 3, 3);
        painter->setPen(ntColor(Tokens::NodeTitle, 230));
        painter->drawText(badgeRect, Qt::AlignCenter, badge);
        painter->restore();
    }

    // socket name labels — shown on hover or when cursor is nearby during drag
    if (isHovered || showingSocketNames) {
        painter->save();
        painter->setRenderHint(QPainter::TextAntialiasing);

        QFont labelFont = painter->font();
        labelFont.setPixelSize(10);
        painter->setFont(labelFont);

        QFontMetrics fm(labelFont);
        const int labelH = 14;
        const int pad = 3;
        const int portRadius = 7;
        const int gap = 4;

        auto drawLabel = [&](const QString& labelName, QPointF portPos,
                             bool isIn) {
            int textW = fm.horizontalAdvance(labelName);
            int rectW = textW + pad * 2;
            qreal x = isIn ? portPos.x() + portRadius + gap
                           : portPos.x() - portRadius - gap - rectW;
            qreal y = portPos.y() - labelH / 2.0;

            QRectF bgRect(x, y, rectW, labelH);
            painter->setPen(Qt::NoPen);
            painter->setBrush(ntColor(Tokens::NodeBorder, 160));
            painter->drawRoundedRect(bgRect, 3, 3);

            painter->setPen(ntColor(Tokens::NodeTitle, 220));
            painter->drawText(bgRect, Qt::AlignCenter, labelName);
        };

        for (auto& port : inPorts)
            drawLabel(port->displayName(), port->pos(), true);

        // for (auto& port : outPorts)
        //     drawLabel(port->name, port->pos(), false);

        painter->restore();
    }
}

Node::~Node()
{
    // remove ownership from scene else scene will try to
    // clean it up after it's been deleted
    if (this->scene())
        this->scene()->removeItem(this);

    // The ports are child items, which ~QGraphicsItem would delete, but
    // they're also PortPtrs a connection may still hold. Hand them to their
    // shared pointers alone, and drop their connections: a port and a
    // connection point at each other, so otherwise neither is ever freed.
    for (auto* ports : {&inPorts, &outPorts}) {
        for (const auto& port : std::as_const(*ports)) {
            port->connections.clear();
            port->setParentItem(nullptr);
        }
        ports->clear();
    }
}

QString Port::id() const { return _id; }

Port::Port(QGraphicsObject* parent) : QGraphicsObject(parent)
{
    setCursor(Qt::ClosedHandCursor);

    // this->setFlag(QGraphicsItem::ItemIsSelectable, false);
    this->setFlag(QGraphicsItem::ItemSendsScenePositionChanges);

    _radius = 7;
    name = "";
    portType = PortType::In;
    _id = QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QRectF Port::boundingRect() const
{
    // return QRectF(-_radius, -_radius, _radius * 2, _radius * 2);

    // add extra space for hit testing
    return QRectF(-_radius * 2, -_radius * 2, _radius * 4, _radius * 4);
}

QRectF Port::actualRect() const
{
    return QRectF(-_radius, -_radius, _radius * 2, _radius * 2);
}

void Port::setCenter(float x, float y)
{
    // auto rect = this->boundingRect();
    // setPos(QPointF(x - rect.x() / 2, y - rect.y() / 2));
    setPos(QPointF(x, y));
}

QVariant Port::itemChange(GraphicsItemChange change, const QVariant& value)
{
    if (change == ItemScenePositionHasChanged) {
        for (auto con : connections) {
            con->updatePosFromPorts();
            con->updatePathFromPositions();
        }
    }
    return value;
}

void Port::removeConnection(ConnectionPtr con)
{
    // todo: make sure this does what it's supposed to do
    connections.removeOne(con);
}

void Port::paint(QPainter* painter, QStyleOptionGraphicsItem const* option,
                 QWidget* widget)
{
    auto rect = actualRect();

    QPen pen(ntColor(Tokens::NodeBorder, 250), 1.0f);
    painter->setPen(pen);

    // background
    QPainterPath bgPath;
    bgPath.setFillRule(Qt::WindingFill);
    // bgPath.addRoundedRect(-_radius, _radius, rect.width(), rect.height(),
    // rect.width() / 2, rect.height() / 2);
    bgPath.addRoundedRect(rect, _radius, _radius);
    painter->fillPath(bgPath, QBrush(ntColor(Tokens::SocketFill)));

    // draw border; a missing port (its shader input is gone) in red
    painter->setPen(QPen(missing ? ntColor(Tokens::DiagError) : ntColor(Tokens::NodeBorder), 3));
    painter->drawRoundedRect(rect, rect.width() / 2, rect.height() / 2);
}

Port::~Port()
{
    // remove ownership from scene else scene will try to
    // clean it up after it's been deleted
    if (this->scene())
        this->scene()->removeItem(this);
}

Connection::Connection()
{
    pos1 = QPointF(0, 0);
    pos2 = QPointF(0, 0);

    connectState = ConnectionState::Complete;

    auto pen = QPen(ntColor(Tokens::Wire));
    pen.setBrush(ntColor(Tokens::WireSelected));
    pen.setCapStyle(Qt::RoundCap);
    pen.setWidth(lineThickness);
    setPen(pen);
}

void Connection::updatePosFromPorts()
{
    pos1 = startPort->scenePos();
    pos2 = endPort->scenePos();
}

void Connection::updatePathFromPositions()
{
    p = QPainterPath();
    p.moveTo(pos1);

    qreal dx = pos2.x() - pos1.x();
    qreal dy = pos2.y() - pos1.y();

    QPointF ctr1(pos1.x() + dx * 0.5, pos1.y());
    QPointF ctr2(pos2.x() - dx * 0.5, pos2.y());

    p.cubicTo(ctr1, ctr2, pos2);
    p.setFillRule(Qt::OddEvenFill);

    setPath(p);
}

void Connection::paint(QPainter* painter,
                       const QStyleOptionGraphicsItem* option, QWidget* widget)
{
    painter->setRenderHint(QPainter::Antialiasing);
    painter->save();

    if (connectState == ConnectionState::Dragging) {
        QPen pen(ntColor(Tokens::WireDragging), lineThickness);
        pen.setStyle(Qt::DashLine);
        pen.setDashOffset(4);
        painter->setPen(pen);
        painter->drawPath(p);

        painter->setPen(QPen(ntColor(Tokens::NodeBorder), 3));
        painter->setBrush(QBrush(ntColor(Tokens::WireDragging)));
        painter->drawEllipse(pos1, 7, 7);

        painter->setPen(Qt::NoPen);
        painter->drawEllipse(pos2, 6, 6);
    }
    if (connectState == ConnectionState::Complete) {
        QPen pen(ntColor(Tokens::Wire), lineThickness);
        painter->setPen(pen);
        painter->drawPath(p);

        painter->setPen(QPen(ntColor(Tokens::NodeBorder), 3));
        painter->setBrush(QBrush(ntColor(Tokens::Wire)));
        painter->drawEllipse(pos1, 7, 7);
        painter->drawEllipse(pos2, 7, 7);
    }

    painter->restore();

    Q_UNUSED(option);
    Q_UNUSED(widget);
}

Connection::~Connection()
{
    // remove ownership from scene else scene will try to
    // clean it up after it's been deleted
    if (this->scene())
        this->scene()->removeItem(this);
}

} // namespace nodegraph