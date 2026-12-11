#ifndef CONFIRMEDTOGGLEBUTTON_H
#define CONFIRMEDTOGGLEBUTTON_H

#include <QPushButton>

class ConfirmedToggleButton final : public QPushButton
{
public:
    using QPushButton::QPushButton;

protected:
    // Only setChecked() from the device status handler changes the indicator.
    void nextCheckState() override {}
};

#endif
