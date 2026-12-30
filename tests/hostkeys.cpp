// The physical key behind a Qt key event, as the PC's scan code that the
// emulated CPC reads. On macOS this is by virtual key code, not by the
// character the layout gives, so US, Spanish and French keyboards match.

#include <QApplication>
#include <QKeyEvent>

#include "check.h"
#include "core/keymap.h"
#include "hostkeys.h"

using namespace tuxape;

namespace {

uint8_t pc(int key, quint32 nativeVirtualKey, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    // nativeScanCode is 0 on macOS: Qt puts the virtual key code there.
    QKeyEvent event(QEvent::KeyPress, key, modifiers, 0, nativeVirtualKey, 0);
    event.setTimestamp(1);  // as a real, non-synthetic event has
    return pcKeyFromEvent(&event);
}

}  // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);

#ifdef Q_OS_MACOS
    // Letters and digits by physical position.
    CHECK(pc(Qt::Key_A, 0x00 ) == PcA);
    CHECK(pc(Qt::Key_Z, 0x06 ) == PcZ);
    CHECK(pc(Qt::Key_Q, 0x0C ) == PcQ);
    CHECK(pc(Qt::Key_M, 0x2E ) == PcM);
    CHECK(pc(Qt::Key_1, 0x12 ) == Pc1);
    CHECK(pc(Qt::Key_0, 0x1D ) == Pc0);
    // The layout changes the character, not the key.
    CHECK(pc(Qt::Key_QuoteLeft, 0x00 ) == PcA);  // AZERTY: A key prints Q
    CHECK(pc(Qt::Key_Colon, 0x2E ) == PcM);
    // Punctuation and control keys.
    CHECK(pc(Qt::Key_Return, 0x24 ) == PcReturn);
    CHECK(pc(Qt::Key_Tab, 0x30 ) == PcTab);
    CHECK(pc(Qt::Key_Space, 0x31 ) == PcSpace);
    CHECK(pc(Qt::Key_Backspace, 0x33 ) == PcBackspace);
    CHECK(pc(Qt::Key_Escape, 0x35 ) == PcEscape);
    CHECK(pc(Qt::Key_Minus, 0x1B ) == PcMinus);
    CHECK(pc(Qt::Key_Equal, 0x18 ) == PcEquals);
    CHECK(pc(Qt::Key_BracketLeft, 0x21 ) == PcLeftBracket);
    CHECK(pc(Qt::Key_BracketRight, 0x1E ) == PcRightBracket);
    CHECK(pc(Qt::Key_Semicolon, 0x29 ) == PcSemicolon);
    CHECK(pc(Qt::Key_Apostrophe, 0x27 ) == PcApostrophe);
    CHECK(pc(Qt::Key_QuoteLeft, 0x32 ) == PcGrave);
    CHECK(pc(Qt::Key_Backslash, 0x2A ) == PcBackslash);
    CHECK(pc(Qt::Key_Comma, 0x2B ) == PcComma);
    CHECK(pc(Qt::Key_Period, 0x2F ) == PcPeriod);
    CHECK(pc(Qt::Key_Slash, 0x2C ) == PcSlash);
    CHECK(pc(Qt::Key_unknown, 0x0A ) == PcOem102);  // ISO key left of 1
    // Modifiers: physical Control is Meta in Qt on macOS; Command is the interface's.
    CHECK(pc(Qt::Key_Shift, 0x38 ) == PcLeftShift);
    CHECK(pc(Qt::Key_Shift, 0x3C ) == PcRightShift);
    CHECK(pc(Qt::Key_Meta, 0x3B ) == PcLeftControl);
    CHECK(pc(Qt::Key_Meta, 0x3E ) == PcRightControl);
    CHECK(pc(Qt::Key_Alt, 0x3A ) == PcLeftAlt);
    CHECK(pc(Qt::Key_Alt, 0x3D ) == PcRightAlt);
    CHECK(pc(Qt::Key_CapsLock, 0x39 ) == PcCapsLock);
    CHECK(pc(Qt::Key_Control, 0x37 ) == PcNone);   // Command
    CHECK(pc(Qt::Key_Control, 0x36 ) == PcNone);   // right Command
    // Navigation, keypad and function keys.
    CHECK(pc(Qt::Key_Up, 0x7E ) == PcUp);
    CHECK(pc(Qt::Key_Down, 0x7D ) == PcDown);
    CHECK(pc(Qt::Key_Left, 0x7B ) == PcLeft);
    CHECK(pc(Qt::Key_Right, 0x7C ) == PcRight);
    CHECK(pc(Qt::Key_Home, 0x73 ) == PcHome);
    CHECK(pc(Qt::Key_End, 0x77 ) == PcEnd);
    CHECK(pc(Qt::Key_PageUp, 0x74 ) == PcPageUp);
    CHECK(pc(Qt::Key_PageDown, 0x79 ) == PcPageDown);
    CHECK(pc(Qt::Key_Delete, 0x75 ) == PcDelete);
    CHECK(pc(Qt::Key_F1, 0x7A ) == PcF1);
    CHECK(pc(Qt::Key_F3, 0x63 ) == PcF3);
    CHECK(pc(Qt::Key_F9, 0x65 ) == PcF9);
    CHECK(pc(Qt::Key_F12, 0x6F ) == PcF12);
    CHECK(pc(Qt::Key_0, 0x52, Qt::KeypadModifier ) == PcNum0);
    CHECK(pc(Qt::Key_5, 0x57, Qt::KeypadModifier ) == PcNum5);
    CHECK(pc(Qt::Key_Enter, 0x4C, Qt::KeypadModifier ) == PcNumEnter);
    CHECK(pc(Qt::Key_Slash, 0x4B, Qt::KeypadModifier ) == PcNumDivide);
    CHECK(pc(Qt::Key_Period, 0x41, Qt::KeypadModifier ) == PcNumPeriod);
    // An unknown virtual key code falls back to the character Qt reports.
    CHECK(pc(Qt::Key_B, 0xFF ) == PcB);
    // A known macOS key with no PC equivalent gives nothing, not a character.
    CHECK(pc(Qt::Key_Equal, 0x51, Qt::KeypadModifier ) == PcNone);
#else
    // No native code: the Qt character decides.
    CHECK(pc(Qt::Key_A, 0 ) == PcA);
    CHECK(pc(Qt::Key_Return, 0 ) == PcReturn);
    CHECK(pc(Qt::Key_0, 0 ) == Pc0);
#endif
    CHECK(pc(Qt::Key_F13, 0xFF) == PcNone);
    return checkSummary("hostkeys");
}
