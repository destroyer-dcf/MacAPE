#include "hostkeys.h"

#include <QKeyEvent>

#include "core/keymap.h"

using namespace tuxape;

namespace {

#if defined(Q_OS_LINUX)

// Qt reports X11-style key codes on both X11 and Wayland: the Linux input
// event code plus 8. Event codes up to F12 are the PC scan codes themselves;
// the keys that DirectInput marks as "extended" are numbered differently.
uint8_t fromNativeScanCode(quint32 native)
{
    if (native < 8)
        return PcNone;
    const quint32 code = native - 8;
    if (code <= 0x58)
        return static_cast<uint8_t>(code);
    switch (code) {
    case 96: return PcNumEnter;
    case 97: return PcRightControl;
    case 98: return PcNumDivide;
    case 100: return PcRightAlt;
    case 102: return PcHome;
    case 103: return PcUp;
    case 104: return PcPageUp;
    case 105: return PcLeft;
    case 106: return PcRight;
    case 107: return PcEnd;
    case 108: return PcDown;
    case 109: return PcPageDown;
    case 110: return PcInsert;
    case 111: return PcDelete;
    default: return PcNone;
    }
}

#elif defined(Q_OS_MACOS)

// macOS virtual key codes (Carbon's kVK_*), by physical key position, so the
// layout (US, Spanish, French...) does not change which CPC key is pressed.
uint8_t fromNativeScanCode(quint32 native)
{
    switch (native) {
    case 0x00: return PcA;
    case 0x01: return PcS;
    case 0x02: return PcD;
    case 0x03: return PcF;
    case 0x04: return PcH;
    case 0x05: return PcG;
    case 0x06: return PcZ;
    case 0x07: return PcX;
    case 0x08: return PcC;
    case 0x09: return PcV;
    case 0x0A: return PcOem102;
    case 0x0B: return PcB;
    case 0x0C: return PcQ;
    case 0x0D: return PcW;
    case 0x0E: return PcE;
    case 0x0F: return PcR;
    case 0x10: return PcY;
    case 0x11: return PcT;
    case 0x12: return Pc1;
    case 0x13: return Pc2;
    case 0x14: return Pc3;
    case 0x15: return Pc4;
    case 0x16: return Pc6;
    case 0x17: return Pc5;
    case 0x18: return PcEquals;
    case 0x19: return Pc9;
    case 0x1A: return Pc7;
    case 0x1B: return PcMinus;
    case 0x1C: return Pc8;
    case 0x1D: return Pc0;
    case 0x1E: return PcRightBracket;
    case 0x1F: return PcO;
    case 0x20: return PcU;
    case 0x21: return PcLeftBracket;
    case 0x22: return PcI;
    case 0x23: return PcP;
    case 0x24: return PcReturn;
    case 0x25: return PcL;
    case 0x26: return PcJ;
    case 0x27: return PcApostrophe;
    case 0x28: return PcK;
    case 0x29: return PcSemicolon;
    case 0x2A: return PcBackslash;
    case 0x2B: return PcComma;
    case 0x2C: return PcSlash;
    case 0x2D: return PcN;
    case 0x2E: return PcM;
    case 0x2F: return PcPeriod;
    case 0x30: return PcTab;
    case 0x31: return PcSpace;
    case 0x32: return PcGrave;
    case 0x33: return PcBackspace;
    case 0x35: return PcEscape;
    case 0x38: return PcLeftShift;
    case 0x39: return PcCapsLock;
    case 0x3A: return PcLeftAlt;
    case 0x3B: return PcLeftControl;
    case 0x3C: return PcRightShift;
    case 0x3D: return PcRightAlt;
    case 0x3E: return PcRightControl;
    case 0x41: return PcNumPeriod;
    case 0x43: return PcNumMultiply;
    case 0x45: return PcNumPlus;
    case 0x47: return PcNumLock;
    case 0x4B: return PcNumDivide;
    case 0x4C: return PcNumEnter;
    case 0x4E: return PcNumMinus;
    case 0x52: return PcNum0;
    case 0x53: return PcNum1;
    case 0x54: return PcNum2;
    case 0x55: return PcNum3;
    case 0x56: return PcNum4;
    case 0x57: return PcNum5;
    case 0x58: return PcNum6;
    case 0x59: return PcNum7;
    case 0x5B: return PcNum8;
    case 0x5C: return PcNum9;
    case 0x60: return PcF5;
    case 0x61: return PcF6;
    case 0x62: return PcF7;
    case 0x63: return PcF3;
    case 0x64: return PcF8;
    case 0x65: return PcF9;
    case 0x67: return PcF11;
    case 0x6D: return PcF10;
    case 0x6F: return PcF12;
    case 0x72: return PcInsert;
    case 0x73: return PcHome;
    case 0x74: return PcPageUp;
    case 0x75: return PcDelete;
    case 0x76: return PcF4;
    case 0x77: return PcEnd;
    case 0x78: return PcF2;
    case 0x79: return PcPageDown;
    case 0x7A: return PcF1;
    case 0x7B: return PcLeft;
    case 0x7C: return PcRight;
    case 0x7D: return PcDown;
    case 0x7E: return PcUp;
    default: return PcNone;
    }
}

// Mac keys that exist but have no PC key: Command is the interface's, and
// the others have no CPC equivalent. Do not let fromQtKey() invent one.
bool macKeyHasNoPcKey(quint32 native)
{
    switch (native) {
    case 0x36:  // right Command
    case 0x37:  // left Command
    case 0x3F:  // Fn
    case 0x51:  // keypad =
        return true;
    default:
        return false;
    }
}

#elif defined(Q_OS_WIN)

// Windows gives the scan code with bit 8 set for extended keys, which
// DirectInput folds into bit 7.
uint8_t fromNativeScanCode(quint32 native)
{
    const uint8_t code = native & 0x7F;
    return (native & 0x100) ? code | 0x80 : code;
}

#else

uint8_t fromNativeScanCode(quint32)
{
    return PcNone;
}

#endif

// Used when the platform gives no scan code. This follows what the key
// produces rather than where it is, so it only matches the intended layout
// on a US or UK keyboard.
uint8_t fromQtKey(const QKeyEvent* event)
{
    const int key = event->key();
    const bool keypad = event->modifiers() & Qt::KeypadModifier;

    if (keypad) {
        switch (key) {
        case Qt::Key_0: case Qt::Key_Insert: return PcNum0;
        case Qt::Key_1: case Qt::Key_End: return PcNum1;
        case Qt::Key_2: case Qt::Key_Down: return PcNum2;
        case Qt::Key_3: case Qt::Key_PageDown: return PcNum3;
        case Qt::Key_4: case Qt::Key_Left: return PcNum4;
        case Qt::Key_5: case Qt::Key_Clear: return PcNum5;
        case Qt::Key_6: case Qt::Key_Right: return PcNum6;
        case Qt::Key_7: case Qt::Key_Home: return PcNum7;
        case Qt::Key_8: case Qt::Key_Up: return PcNum8;
        case Qt::Key_9: case Qt::Key_PageUp: return PcNum9;
        case Qt::Key_Period: case Qt::Key_Comma: case Qt::Key_Delete: return PcNumPeriod;
        case Qt::Key_Plus: return PcNumPlus;
        case Qt::Key_Minus: return PcNumMinus;
        case Qt::Key_Asterisk: return PcNumMultiply;
        case Qt::Key_Slash: return PcNumDivide;
        case Qt::Key_Enter: return PcNumEnter;
        }
    }

    static constexpr uint8_t letters[26] = {
        PcA, PcB, PcC, PcD, PcE, PcF, PcG, PcH, PcI, PcJ, PcK, PcL, PcM,
        PcN, PcO, PcP, PcQ, PcR, PcS, PcT, PcU, PcV, PcW, PcX, PcY, PcZ,
    };
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return letters[key - Qt::Key_A];
    if (key >= Qt::Key_1 && key <= Qt::Key_9)
        return static_cast<uint8_t>(Pc1 + (key - Qt::Key_1));

    switch (key) {
    case Qt::Key_0: return Pc0;
    case Qt::Key_Escape: return PcEscape;
    case Qt::Key_Tab: case Qt::Key_Backtab: return PcTab;
    case Qt::Key_Backspace: return PcBackspace;
    case Qt::Key_Return: return PcReturn;
    case Qt::Key_Enter: return PcNumEnter;
    case Qt::Key_Space: return PcSpace;
    case Qt::Key_Shift: return PcLeftShift;
    case Qt::Key_Control: return PcLeftControl;
    case Qt::Key_Alt: return PcLeftAlt;
    case Qt::Key_AltGr: return PcRightAlt;
    case Qt::Key_CapsLock: return PcCapsLock;
    case Qt::Key_Up: return PcUp;
    case Qt::Key_Down: return PcDown;
    case Qt::Key_Left: return PcLeft;
    case Qt::Key_Right: return PcRight;
    case Qt::Key_Home: return PcHome;
    case Qt::Key_End: return PcEnd;
    case Qt::Key_PageUp: return PcPageUp;
    case Qt::Key_PageDown: return PcPageDown;
    case Qt::Key_Insert: return PcInsert;
    case Qt::Key_Delete: return PcDelete;
    case Qt::Key_Minus: case Qt::Key_Underscore: return PcMinus;
    case Qt::Key_Equal: case Qt::Key_Plus: return PcEquals;
    case Qt::Key_BracketLeft: case Qt::Key_BraceLeft: return PcLeftBracket;
    case Qt::Key_BracketRight: case Qt::Key_BraceRight: return PcRightBracket;
    case Qt::Key_Semicolon: case Qt::Key_Colon: return PcSemicolon;
    case Qt::Key_Apostrophe: case Qt::Key_QuoteDbl: return PcApostrophe;
    case Qt::Key_QuoteLeft: case Qt::Key_AsciiTilde: return PcGrave;
    case Qt::Key_Backslash: case Qt::Key_Bar: return PcBackslash;
    case Qt::Key_Comma: case Qt::Key_Less: return PcComma;
    case Qt::Key_Period: case Qt::Key_Greater: return PcPeriod;
    case Qt::Key_Slash: case Qt::Key_Question: return PcSlash;
    default: return PcNone;
    }
}

}  // namespace

uint8_t pcKeyFromEvent(const QKeyEvent* event)
{
#if defined(Q_OS_MACOS)
    // QTest's synthetic events have no native key code and timestamp 0;
    // real events (and ones that set a native code) map by position.
    if (event->nativeVirtualKey() != 0 || event->timestamp() != 0) {
        const quint32 native = event->nativeVirtualKey();
        if (const uint8_t code = fromNativeScanCode(native))
            return code;
        if (macKeyHasNoPcKey(native))
            return PcNone;
    } else if (event->key() == Qt::Key_Meta) {
        return PcLeftControl;  // synthetic Qt event for the physical Control key
    }
#else
    if (const uint8_t code = fromNativeScanCode(event->nativeScanCode()))
        return code;
#endif
    return fromQtKey(event);
}

int numLockFromEvent(const QKeyEvent* event)
{
    if (!(event->modifiers() & Qt::KeypadModifier))
        return -1;
    // With Num Lock on the keypad sends digits; off, it sends navigation keys.
    switch (event->key()) {
    case Qt::Key_0: case Qt::Key_1: case Qt::Key_2: case Qt::Key_3: case Qt::Key_4:
    case Qt::Key_5: case Qt::Key_6: case Qt::Key_7: case Qt::Key_8: case Qt::Key_9:
    case Qt::Key_Period: case Qt::Key_Comma:
        return 1;
    case Qt::Key_Insert: case Qt::Key_End: case Qt::Key_Down: case Qt::Key_PageDown:
    case Qt::Key_Left: case Qt::Key_Clear: case Qt::Key_Right: case Qt::Key_Home:
    case Qt::Key_Up: case Qt::Key_PageUp: case Qt::Key_Delete:
        return 0;
    default:
        return -1;
    }
}
