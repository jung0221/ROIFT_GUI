// The resize grip of a sidebar card: shown only on an open resizable section, a drag gives
// the extra height to the expanding list, the content's minimum stops a drag upward, and a
// double-click returns the card to its natural height.
#include "CollapsibleSection.h"
#include "Theme.h"

#include <QApplication>
#include <QLayout>
#include <QMouseEvent>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cstdio>

namespace
{

int failures = 0;

void check(bool condition, const char *what)
{
    std::printf("%-62s %s\n", what, condition ? "ok" : "FAIL");
    if (!condition)
        ++failures;
}

void settle(QWidget &host)
{
    for (int i = 0; i < 3; ++i)
    {
        QApplication::processEvents();
        if (host.layout())
            host.layout()->activate();
    }
}

void sendMouse(QWidget *target, QEvent::Type type, int dy)
{
    const QPointF local(target->width() / 2.0, target->height() / 2.0 + dy);
    const QPointF global = target->mapToGlobal(QPointF(target->width() / 2.0, target->height() / 2.0)) + QPointF(0, dy);
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, local, global, Qt::LeftButton, held, Qt::NoModifier);
    QApplication::sendEvent(target, &event);
}

void drag(QWidget *grip, int dy)
{
    sendMouse(grip, QEvent::MouseButtonPress, 0);
    sendMouse(grip, QEvent::MouseMove, dy / 2);
    sendMouse(grip, QEvent::MouseMove, dy);
    sendMouse(grip, QEvent::MouseButtonRelease, dy);
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setStyleSheet(Theme::styleSheet());

    QWidget host;
    auto *hostLayout = new QVBoxLayout(&host);
    auto *section = new CollapsibleSection("Labels", "labels", &host);
    auto *content = new QVBoxLayout();
    content->addWidget(new QPushButton("All"));
    auto *tree = new QTreeWidget();
    tree->setMinimumHeight(160);
    content->addWidget(tree);
    section->setContentLayout(content);
    hostLayout->addWidget(section);
    hostLayout->addStretch(1); // the card keeps its size hint instead of sharing the spare height
    host.resize(320, 1400);
    host.show();
    settle(host);

    auto *grip = section->findChild<QWidget *>("sectionGrip");
    auto *body = section->findChild<QWidget *>("sectionBody");
    check(grip && body, "grip and body found");
    if (!grip || !body)
        return 1;
    check(!grip->isVisible(), "no grip on a section that is not resizable");

    section->setResizable(true);
    settle(host);
    check(grip->isVisible(), "a resizable open section shows its grip");

    const int natural = body->height();
    const int naturalTree = tree->height();
    check(section->bodyHeight() == 0, "the natural height is reported as 0");

    drag(grip, 120);
    settle(host);
    check(body->height() == natural + 120, "dragging the grip down grows the body");
    check(tree->height() == naturalTree + 120, "and the list takes the extra height");
    check(section->bodyHeight() == natural + 120, "the dragged height is reported");

    drag(grip, -2000);
    settle(host);
    check(body->height() == body->minimumSizeHint().height(), "dragging up stops at the content's minimum");
    check(tree->height() == tree->minimumHeight(), "where the list is at its own minimum");

    sendMouse(grip, QEvent::MouseButtonDblClick, 0);
    settle(host);
    check(section->bodyHeight() == 0 && body->height() == natural, "a double-click returns to the natural height");

    section->setBodyHeight(natural + 50);
    settle(host);
    check(body->height() == natural + 50, "a stored height is applied");

    section->setExpanded(false);
    settle(host);
    check(!grip->isVisible() && !body->isVisible(), "a folded section hides its grip");
    section->setExpanded(true);
    settle(host);
    check(grip->isVisible() && body->height() == natural + 50, "unfolding keeps the chosen height");

    section->setResizable(false);
    settle(host);
    check(!grip->isVisible() && section->bodyHeight() == 0 && body->height() == natural,
          "turning resizing off restores the natural height");

    std::printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
