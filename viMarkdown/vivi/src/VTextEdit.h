#pragma once

#include "TextEdit.h"

class VTextEdit : public TextEdit
{
public:
    explicit VTextEdit(QWidget *parent = nullptr);
    ~VTextEdit() override = default;

protected:
    void wheelEvent(QWheelEvent *event) override;
};
