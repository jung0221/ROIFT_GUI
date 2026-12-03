#pragma once

#include <QWidget>

class QToolButton;
class QLayout;
class QScrollArea;

// A lightweight, multi-open accordion section: a clickable header that expands
// or collapses a content area below it. Unlike QToolBox, several sections can be
// open at once, which suits a vertical tool sidebar.
//
// Visually the section is one panel card — the only box drawn around its
// contents. Groups placed inside it are labels over content, never further
// frames, so the sidebar reads as a stack of cards instead of nested rectangles.
// The section is named "<sectionName>Section"; the card, header and body carry
// the shared object names "sectionCard", "sectionHeader" and "sectionBody" that
// Theme::styleSheet() paints, and the resize grip is "sectionGrip".
class CollapsibleSection : public QWidget
{
    Q_OBJECT
public:
    // sectionName is a stable identifier used for QSS object names and for
    // persisting the expanded state via QSettings.
    explicit CollapsibleSection(const QString &title, const QString &sectionName, QWidget *parent = nullptr);

    // Takes ownership of `layout` and installs it as the content layout.
    void setContentLayout(QLayout *layout);

    void setExpanded(bool expanded);
    bool isExpanded() const;

    // A resizable section shows a grip on its card's bottom edge. Dragging it
    // sets the body's height; the extra goes to the content's expanding widget
    // (a list or table), so only make a section resizable if it has one.
    // Double-clicking the grip returns to the natural height.
    void setResizable(bool resizable);
    bool isResizable() const { return m_resizable; }

    // 0 is the natural height, decided by the content layout. Any other value is
    // raised to the content's minimum height.
    void setBodyHeight(int height);
    int bodyHeight() const { return m_bodyHeight; }

    QString sectionName() const { return m_sectionName; }

signals:
    void toggledExpanded(bool expanded);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void applyExpandedState();
    void paintGrip();

    QString m_sectionName;
    QWidget *m_card = nullptr;
    QToolButton *m_headerButton = nullptr;
    QWidget *m_contentWidget = nullptr;
    QWidget *m_grip = nullptr;
    bool m_expanded = true;
    bool m_resizable = false;
    int m_bodyHeight = 0;
    int m_dragStartY = 0;
    int m_dragStartHeight = -1; // -1: no drag in progress
};
