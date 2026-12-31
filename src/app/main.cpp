#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QTimer>

#include <tuple>

#include "audiooutput.h"
#include "core/version.h"
#include "emulator.h"
#include "filedialogs.h"
#include "language.h"
#include "mainwindow.h"
#include "programfolder.h"
#include "theme.h"
#include "welcome.h"

int main(int argc, char* argv[])
{
    // Under Wayland the system places the windows; through XWayland TuxAPE
    // puts them back where they were, if the user asked for it (Settings,
    // General) and nothing else was asked for.
    if (Settings::kWindowsThroughX11Offered && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")
        && Settings::windowsThroughX11Possible() && Settings::windowsThroughX11Wanted())
        qputenv("QT_QPA_PLATFORM", "xcb");
    QApplication app(argc, argv);
    // Qt's file windows, for TuxAPE and its plugins (see filedialogs.h).
    useOwnFileDialogs();
    QApplication::setApplicationName("TuxAPE");
    QApplication::setApplicationVersion(tuxape::versionString());
    QApplication::setApplicationDisplayName("MacAPE");
    QApplication::setOrganizationName("TuxAPE");
    // Its icon, in the window and the task bar; the menu entry
    // (tools/linux-desktop/tuxape.desktop) is found by its name.
    Q_INIT_RESOURCE(macape);
    QIcon icon;
    for (const int size : {16, 32, 64, 128, 256, 512})
        icon.addFile(QStringLiteral(":/icons/macape-%1.png").arg(size), QSize(size, size));
    QApplication::setWindowIcon(icon);
    QGuiApplication::setDesktopFileName(QStringLiteral("tuxape"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QObject::tr("Amstrad CPC / Plus emulator"));
    parser.addHelpOption();
    parser.addVersionOption();
    // For automated checks of the user interface: save a picture of the
    // window after a delay, then quit.
    const QCommandLineOption grabOption("grab", QObject::tr("Save a picture of the window to <file> and quit."),
                                        "file");
    const QCommandLineOption grabDelayOption("grab-after", QObject::tr("Milliseconds to wait before --grab."),
                                             "ms", "3000");
    // What a TuxAPE gives the one it starts again (Settings > Language):
    // the machine's state, the discs in the drives, the tape.
    QCommandLineOption resumeOption("resume", QObject::tr("A state to take the machine back to, then delete."), "file");
    QCommandLineOption insertOption("insert", QObject::tr("A disc to put in a drive, as A:file."), "drive:file");
    QCommandLineOption tapeOption("tape", QObject::tr("A tape to put in the deck."), "file");
    for (QCommandLineOption* option : {&resumeOption, &insertOption, &tapeOption})
        option->setFlags(QCommandLineOption::HiddenFromHelp);
    // WinAPE's /SYM: the symbols of a program, for the debugger and the
    // breakpoints' conditions.
    const QCommandLineOption symbolsOption("sym", QObject::tr("Load a file of assembler symbols, for the debugger."), "file");
    parser.addOptions({grabOption, grabDelayOption, symbolsOption, resumeOption, insertOption, tapeOption});
    parser.addPositionalArgument("disc", QObject::tr("Disc image to put in drive A:."), "[disc]");
    parser.process(app);

    // A folder made by tools/make-dist.sh has the ROMs and the profiles
    // beside the program: they are taken from there, unless the variables
    // say otherwise. Its roms/ holds every ROM, the machines' own in
    // roms/system/, and its profile/ the profiles. A folder made before,
    // with WinAPE's ROM/ and Profile/, is read as it is.
    // Installed by the package, the ROMs and profiles it comes with are
    // read where it put them, the user's own ROMs in their TuxAPE folder.
    const QDir beside(programFolder()), own(userFolder());
    const bool romFolderGiven = !qEnvironmentVariableIsEmpty("MACAPE_ROM_DIR");
    for (const auto& [variable, where, folders] :
         {std::tuple{"MACAPE_ROM_DIR", &beside, QStringList{"ROM", "roms"}},
          std::tuple{"MACAPE_USER_ROM_DIR", &own, QStringList{"roms"}},
          std::tuple{"MACAPE_PROFILE_DIR", &beside, QStringList{"profile", "Profile"}}})
        for (const QString& folder : folders)
            if (qEnvironmentVariableIsEmpty(variable) && where->exists(folder))
                qputenv(variable, QFile::encodeName(where->filePath(folder)));
    // No ROMs beside the program (a development build): the user's own folder
    // is the ROM folder too, unless another one was chosen or given.
    if (qEnvironmentVariableIsEmpty("MACAPE_ROM_DIR") && own.exists("roms"))
        qputenv("MACAPE_ROM_DIR", QFile::encodeName(own.filePath("roms")));

    // Filled when TuxAPE is to start again, once everything below is
    // closed and written.
    QStringList restart;
    int result = 0;
    {
        // Declared before the emulator, which uses it until it is destroyed.
        AudioOutput audio;
        Emulator emulator;
        Settings settings;
        settings.load();
        // A folder chosen in an earlier run is used, unless the environment
        // says where the ROMs are.
        if (!romFolderGiven && !settings.romFolder.isEmpty() && QFileInfo(settings.romFolder).isDir())
            qputenv("MACAPE_ROM_DIR", QFile::encodeName(settings.romFolder));
        // The language of the windows, before any is made.
        if (!useLanguage(settings.language))
            settings.language = kSourceLanguage;
        // The look of the windows, before any is made.
        if (settings.followSystemTheme)
            applySystemTheme();
        else
            applyTheme(settings.darkTheme ? Theme::Dark : Theme::Light);
        QString error = emulator.setupMachine(settings.machine, true);
        if (!error.isEmpty() && settings.machine == tuxape::stockMachine(tuxape::CpcModel::Cpc6128)) {
            // First start without ROMs: ask for the folder that holds them,
            // and keep it in the settings for the next runs.
            const QString title = QApplication::applicationDisplayName();
            QString why = QObject::tr("MacAPE needs the Amstrad CPC ROM images to start.\n\n"
                                       "Choose the folder that holds them: roms/ or roms/system/ inside it.");
            for (;;) {
                QMessageBox ask(QMessageBox::Information, title, why, QMessageBox::NoButton);
                QAbstractButton* choose = ask.addButton(QObject::tr("Choose Folder..."), QMessageBox::AcceptRole);
                ask.addButton(QObject::tr("Quit"), QMessageBox::RejectRole);
                ask.exec();
                if (ask.clickedButton() != choose)
                    return 0;
                QString start = settings.romFolder;
                if (start.isEmpty() || !QFileInfo(start).isDir())
                    start = own.filePath("roms");
                const QString folder = QFileDialog::getExistingDirectory(nullptr, QObject::tr("Select the ROM folder"),
                                                                        start, QFileDialog::ShowDirsOnly);
                if (folder.isEmpty())
                    continue;
                qputenv("MACAPE_ROM_DIR", QFile::encodeName(folder));
                error = emulator.setupMachine(settings.machine, true);
                if (error.isEmpty()) {
                    settings.romFolder = folder;
                    if (!settings.save())
                        QMessageBox::warning(nullptr, title, QObject::tr("Cannot save the settings to %1.")
                                                                 .arg(QDir::toNativeSeparators(Settings::file())));
                    break;
                }
                why = QObject::tr("%1.\n\nThat folder does not have all the ROM images MacAPE needs: OS6128.ROM, "
                                  "BASIC1-1.ROM and AMSDOS.ROM. Choose another folder, or Quit.")
                          .arg(error.left(1).toUpper() + error.mid(1));
            }
        } else if (!error.isEmpty()) {
            // The machine may not start, but the Setup window is there to put
            // that right.
            const QString message = error.left(1).toUpper() + error.mid(1) + ".";
            QMessageBox::warning(nullptr, QApplication::applicationName(),
                                 QObject::tr("%1\n\nChoose other ROM images in Settings > Memory.").arg(message));
        }

        // Without a sound device the emulator runs silent.
        if (audio.open(44100))
            emulator.setAudioOutput(&audio);

        // The keyboard layout as the user left it, if it was ever changed.
        tuxape::KeyMap keys;
        if (Settings::loadKeyMap(keys))
            emulator.setKeyMap(keys);

        MainWindow window(&emulator);
        window.applySettings(settings);
        // The plugins of the plugins folder, but for those the user turned off.
        window.loadPlugins();
        const auto open = [&] {
            // Where the windows were when TuxAPE last left, and those that were
            // open open again.
            window.placeMainWindow();
            window.show();
            window.reopenWindows();
            if (!parser.positionalArguments().isEmpty())
                window.insertDiscFile(0, parser.positionalArguments().first());
            for (const QString& disc : parser.values(insertOption)) {
                const int drive = disc.isEmpty() ? -1 : disc.at(0).toUpper().unicode() - 'A';
                if (drive >= 0 && drive < 4 && disc.mid(1, 1) == ":")
                    window.insertDiscFile(drive, disc.mid(2));
            }
            if (parser.isSet(tapeOption))
                window.insertTapeFile(parser.value(tapeOption));
            for (const QString& path : parser.values(symbolsOption))
                if (!emulator.loadSymbolFile(path))
                    QMessageBox::warning(&window, window.windowTitle(),
                                         QObject::tr("Invalid Symbol File: %1").arg(QDir::toNativeSeparators(path)));
            if (parser.isSet(resumeOption))
                window.resumeFrom(parser.value(resumeOption));
            emulator.start();
        };
        // The welcome picture stays three seconds on the screen, by itself;
        // the window and the machine come after it. Not if the user would
        // rather not see it, if a picture of the window is what was asked
        // for, or if TuxAPE is only starting again.
        if (settings.welcomePicture && !parser.isSet(grabOption) && !parser.isSet(resumeOption))
            showWelcome(open);
        else
            open();

        if (parser.isSet(grabOption)) {
            QTimer::singleShot(parser.value(grabDelayOption).toInt(), &window, [&] {
                window.grab().save(parser.value(grabOption));
                window.close();
            });
        }

        result = app.exec();
        restart = window.restartArguments();
    }
    // Everything is closed and written: the TuxAPE that comes next can
    // start, in the language now chosen.
    if (!restart.isEmpty())
        QProcess::startDetached(QCoreApplication::applicationFilePath(), restart);
    return result;
}
