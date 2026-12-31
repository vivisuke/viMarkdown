#include "VTextEdit.h"

#include <QWheelEvent>

VTextEdit::VTextEdit(QWidget *parent)
    : TextEdit(parent)
{
    setPlaceholderText(QString());
    setMarkdownHighlight(false);
    setViEnabled(true);
}

void VTextEdit::wheelEvent(QWheelEvent *event)
{
    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        const int delta = (event->angleDelta().y() != 0) ? event->angleDelta().y() : event->angleDelta().x();
        if (delta != 0)
            emitFontSizeChange(delta > 0 ? 1 : -1);
        event->accept();
        return;
    }
    TextEdit::wheelEvent(event);
}
