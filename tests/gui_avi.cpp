// AVI recording: the emulator writes pictures and sound into one RIFF file.
// Runs without a display or a sound card.

#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include "check.h"
#include "emulator.h"
#include "settings.h"

namespace {

uint32_t little(const QByteArray& data, int at, int bytes)
{
    uint32_t value = 0;
    for (int i = 0; i < bytes; ++i)
        value |= static_cast<uint32_t>(static_cast<uint8_t>(data[at + i])) << (8 * i);
    return value;
}

}  // namespace

int main(int argc, char* argv[])
{
    QTemporaryDir folder;
    Settings::setFile(folder.filePath("TuxAPE.ini"));
    QApplication app(argc, argv);

    Emulator emulator;
    if (!emulator.setupMachine(tuxape::CpcModel::Cpc6128).isEmpty()) {
        std::printf("ROM images not found; skipping\n");
        return 77;
    }
    const QString path = folder.filePath("capture.avi");
    emulator.start();
    CHECK(emulator.startAviRecording(path));
    QTest::qWait(800);
    emulator.stopAviRecording();
    emulator.stop();

    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    const QByteArray avi = file.readAll();
    CHECK(avi.size() > 10000);
    CHECK(avi.left(4) == "RIFF");
    CHECK(avi.mid(8, 4) == "AVI ");
    CHECK(little(avi, 4, 4) == static_cast<uint32_t>(avi.size() - 8));
    CHECK(avi.contains("MJPG"));
    CHECK(avi.contains("00dc"));
    CHECK(avi.contains("01wb"));
    CHECK(avi.right(4) != "idx1");  // the index is followed by its entries
    CHECK(little(avi, 48, 4) >= 10);  // pictures written at 50 a second
    return checkSummary("gui_avi");
}
