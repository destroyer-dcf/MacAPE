#include "mcpserver.h"

#include <algorithm>
#include <cstring>
#include <map>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

#include "debuggerdialog.h"
#include "discmanager.h"
#include "emulator.h"
#include "fdcdialog.h"
#include "mainwindow.h"
#include "mcputil.h"
#include "pluginmanager.h"
#include "settings.h"

#include "core/asic.h"
#include "core/cartridge.h"
#include "core/cpc.h"
#include "core/crtc.h"
#include "core/dandanator.h"
#include "core/fdc.h"
#include "core/files.h"
#include "core/setup.h"
#include "core/xmem.h"

namespace {

using namespace mcputil;

QString dandanatorBootName(tuxape::Dandanator::Boot boot)
{
    switch (boot) {
    case tuxape::Dandanator::Boot::Slot31: return QStringLiteral("slot31");
    case tuxape::Dandanator::Boot::Machine: return QStringLiteral("machine");
    case tuxape::Dandanator::Boot::Cartridge: break;
    }
    return QStringLiteral("cartridge");
}

bool parseDandanatorBoot(const QString& text, tuxape::Dandanator::Boot& boot)
{
    const QString value = text.trimmed().toLower();
    if (value == QLatin1String("cartridge"))
        boot = tuxape::Dandanator::Boot::Cartridge;
    else if (value == QLatin1String("slot31") || value == QLatin1String("slot_31"))
        boot = tuxape::Dandanator::Boot::Slot31;
    else if (value == QLatin1String("machine"))
        boot = tuxape::Dandanator::Boot::Machine;
    else
        return false;
    return true;
}

tuxape::Card parseCard(const QString& text, bool& ok)
{
    const QString value = text.trimmed().toLower();
    ok = true;
    if (value == QLatin1String("none") || value.isEmpty())
        return tuxape::Card::None;
    if (value == QLatin1String("xmem") || value == QLatin1String("x-mem"))
        return tuxape::Card::Xmem;
    if (value == QLatin1String("xmass") || value == QLatin1String("x-mass"))
        return tuxape::Card::Xmass;
    if (value == QLatin1String("dandanator"))
        return tuxape::Card::Dandanator;
    ok = false;
    return tuxape::Card::None;
}

QString cardName(tuxape::Card card)
{
    switch (card) {
    case tuxape::Card::Xmem: return QStringLiteral("xmem");
    case tuxape::Card::Xmass: return QStringLiteral("xmass");
    case tuxape::Card::Dandanator: return QStringLiteral("dandanator");
    case tuxape::Card::None: break;
    }
    return QStringLiteral("none");
}

QJsonObject machineJson(const tuxape::MachineConfig& config)
{
    QJsonObject o;
    o.insert(QStringLiteral("model"), modelName(tuxape::modelOf(config)));
    switch (config.ram) {
    case tuxape::RamExpansion::None: o.insert(QStringLiteral("ram"), QStringLiteral("64k")); break;
    case tuxape::RamExpansion::Internal: o.insert(QStringLiteral("ram"), QStringLiteral("128k")); break;
    case tuxape::RamExpansion::Dk256: o.insert(QStringLiteral("ram"), QStringLiteral("256k")); break;
    case tuxape::RamExpansion::Yarek4M: o.insert(QStringLiteral("ram"), QStringLiteral("4m")); break;
    }
    o.insert(QStringLiteral("silicon_disc"), config.siliconDisc);
    o.insert(QStringLiteral("lower_rom"), QString::fromStdString(config.lowerRom));
    QJsonArray uppers;
    for (const std::string& rom : config.upperRoms)
        uppers.append(QString::fromStdString(rom));
    o.insert(QStringLiteral("upper_roms"), uppers);
    o.insert(QStringLiteral("rom32"), config.rom32);
    o.insert(QStringLiteral("disable_all_roms"), config.disableAllRoms);
    o.insert(QStringLiteral("only_lower0_and7"), config.onlyLower0And7);
    o.insert(QStringLiteral("cartridge"), QString::fromStdString(config.cartridge));
    o.insert(QStringLiteral("cartridge_enabled"), config.cartridgeEnabled);
    o.insert(QStringLiteral("plus"), config.plus);
    o.insert(QStringLiteral("large_cartridges"), config.largeCartridges);
    o.insert(QStringLiteral("c4cpc"), config.c4cpc);
    o.insert(QStringLiteral("c4cpc_card"), QString::fromStdString(config.c4cpcCard));
    o.insert(QStringLiteral("c4cpc_switches"), config.c4cpcSwitches);
    o.insert(QStringLiteral("multiface_rom"), QString::fromStdString(config.multifaceRom));
    o.insert(QStringLiteral("multiface_enabled"), config.multifaceEnabled);
    QJsonArray cards;
    for (tuxape::Card card : config.cards)
        cards.append(cardName(card));
    o.insert(QStringLiteral("cards"), cards);
    QJsonObject xmem;
    xmem.insert(QStringLiteral("ram6128"), config.xmem.ram6128);
    xmem.insert(QStringLiteral("boot_rom"), config.xmem.bootRom);
    xmem.insert(QStringLiteral("rom_free"), config.xmem.romFree);
    xmem.insert(QStringLiteral("read_rom"), config.xmem.readRom);
    o.insert(QStringLiteral("xmem_switches"), xmem);
    o.insert(QStringLiteral("xmem_flash"), QString::fromStdString(config.xmemFlash));
    o.insert(QStringLiteral("xmass_disc"), QString::fromStdString(config.xmassDisc));
    o.insert(QStringLiteral("dandanator_file"), QString::fromStdString(config.dandanatorFile));
    o.insert(QStringLiteral("dandanator_boot"), dandanatorBootName(config.dandanatorBoot));
    return o;
}

QJsonObject gotekJson(DiscManager* discs)
{
    const DiscManager::GotekState state = discs->gotekState();
    QJsonObject o;
    o.insert(QStringLiteral("drive"), state.drive);
    o.insert(QStringLiteral("drive_letter"),
             state.drive >= 0 ? QString(QChar('A' + state.drive)) : QString());
    o.insert(QStringLiteral("fitted"), state.drive >= 0);
    o.insert(QStringLiteral("key_in"), state.keyIn);
    o.insert(QStringLiteral("key"), discs->gotekKey());
    o.insert(QStringLiteral("display"), state.digits);
    o.insert(QStringLiteral("image"), state.image);
    o.insert(QStringLiteral("slot"), state.slot);
    o.insert(QStringLiteral("slot_count"), state.slotCount);
    o.insert(QStringLiteral("direct_access"), state.directAccess);
    return o;
}

QString crtcTypeName(tuxape::CrtcType type)
{
    switch (type) {
    case tuxape::CrtcType::HD6845S: return QStringLiteral("HD6845S");
    case tuxape::CrtcType::UM6845R: return QStringLiteral("UM6845R");
    case tuxape::CrtcType::MC6845: return QStringLiteral("MC6845");
    case tuxape::CrtcType::AsicPlus: return QStringLiteral("ASIC Plus");
    case tuxape::CrtcType::PreAsic: return QStringLiteral("Pre-ASIC");
    }
    return QString();
}

QJsonObject crtcJson(Emulator* emulator)
{
    QJsonObject o;
    emulator->withMachine([&](tuxape::Cpc& cpc) {
        const tuxape::Crtc& crtc = cpc.crtc();
        o.insert(QStringLiteral("type"), static_cast<int>(crtc.type()));
        o.insert(QStringLiteral("type_name"), crtcTypeName(crtc.type()));
        o.insert(QStringLiteral("selected"), crtc.selected());
        QJsonArray registers;
        for (int i = 0; i < 32; ++i)
            registers.append(static_cast<int>(crtc.reg(i)));
        o.insert(QStringLiteral("registers"), registers);
        o.insert(QStringLiteral("hcc"), static_cast<int>(crtc.hcc()));
        o.insert(QStringLiteral("vcc"), static_cast<int>(crtc.vcc()));
        o.insert(QStringLiteral("vlc"), static_cast<int>(crtc.vlc()));
        o.insert(QStringLiteral("vtac"), static_cast<int>(crtc.vtac()));
        o.insert(QStringLiteral("hsc"), static_cast<int>(crtc.hsc()));
        o.insert(QStringLiteral("vsc"), static_cast<int>(crtc.vsc()));
        o.insert(QStringLiteral("ma"), static_cast<int>(crtc.ma()));
        o.insert(QStringLiteral("ra"), static_cast<int>(crtc.ra()));
        o.insert(QStringLiteral("hsync"), crtc.hsync());
        o.insert(QStringLiteral("vsync"), crtc.vsync());
        o.insert(QStringLiteral("display_enable"), crtc.displayEnable());
        o.insert(QStringLiteral("odd_frame"), crtc.oddFrame());
        o.insert(QStringLiteral("asic_line"), static_cast<int>(crtc.asicLine()));
        o.insert(QStringLiteral("frame_line"), crtc.frameLine());
        o.insert(QStringLiteral("in_vertical_adjust"), crtc.inVerticalAdjust());
    });
    return o;
}

QJsonObject asicJson(Emulator* emulator)
{
    QJsonObject o;
    emulator->withMachine([&](tuxape::Cpc& cpc) {
        const tuxape::Asic& asic = cpc.asic();
        o.insert(QStringLiteral("plus"), cpc.plus());
        o.insert(QStringLiteral("unlocked"), asic.unlocked());
        o.insert(QStringLiteral("rmr2"), static_cast<int>(asic.rmr2()));
        QJsonArray palette;
        for (int i = 0; i < 32; ++i)
            palette.append(static_cast<int>(asic.colour(i)));
        o.insert(QStringLiteral("palette"), palette);
        QJsonArray sprites;
        for (int i = 0; i < 16; ++i) {
            const tuxape::Asic::Sprite& s = asic.sprite(i);
            QJsonObject sprite;
            sprite.insert(QStringLiteral("x"), s.x);
            sprite.insert(QStringLiteral("y"), s.y);
            sprite.insert(QStringLiteral("mag_x"), s.magX);
            sprite.insert(QStringLiteral("mag_y"), s.magY);
            sprites.append(sprite);
        }
        o.insert(QStringLiteral("sprites"), sprites);
        o.insert(QStringLiteral("sprites_shown"), asic.spritesShown());
        o.insert(QStringLiteral("raster_interrupt_line"), static_cast<int>(asic.rasterInterruptLine()));
        o.insert(QStringLiteral("split_line"), static_cast<int>(asic.splitLine()));
        o.insert(QStringLiteral("split_address"), static_cast<int>(asic.splitAddress()));
        o.insert(QStringLiteral("scroll"), static_cast<int>(asic.scroll()));
        o.insert(QStringLiteral("interrupt_vector"), static_cast<int>(asic.interruptVector()));
        o.insert(QStringLiteral("dcsr"), static_cast<int>(asic.dcsr()));
        o.insert(QStringLiteral("sound_channels_on"), asic.soundChannelsOn());
        QJsonArray channels;
        for (int i = 0; i < 3; ++i) {
            const tuxape::Asic::Channel& c = asic.channel(i);
            QJsonObject channel;
            channel.insert(QStringLiteral("address"), static_cast<int>(c.address));
            channel.insert(QStringLiteral("prescaler"), static_cast<int>(c.prescaler));
            channel.insert(QStringLiteral("loop_start"), static_cast<int>(c.loopStart));
            channel.insert(QStringLiteral("repeats"), static_cast<int>(c.repeats));
            channel.insert(QStringLiteral("pause"), static_cast<int>(c.pause));
            channel.insert(QStringLiteral("pause_lines"), static_cast<int>(c.pauseLines));
            channels.append(channel);
        }
        o.insert(QStringLiteral("channels"), channels);
    });
    return o;
}

QJsonObject fdcStatusJson(Emulator* emulator)
{
    QJsonObject o;
    emulator->withMachine([&](tuxape::Cpc& cpc) {
        const tuxape::Fdc& fdc = cpc.fdc();
        const tuxape::Fdc::View view = fdc.view(cpc.microseconds());
        o.insert(QStringLiteral("status"), static_cast<int>(view.status));
        o.insert(QStringLiteral("status_bits"), FdcDialog::statusBits(0, view.status));
        const QString phase = view.phase == tuxape::Fdc::View::Phase::Command ? QStringLiteral("command")
                              : view.phase == tuxape::Fdc::View::Phase::Execution ? QStringLiteral("execution")
                                                                                   : QStringLiteral("result");
        o.insert(QStringLiteral("phase"), phase);
        QString stage = QStringLiteral("none");
        switch (view.stage) {
        case tuxape::Fdc::View::Stage::Search: stage = QStringLiteral("search"); break;
        case tuxape::Fdc::View::Stage::Transfer: stage = QStringLiteral("transfer"); break;
        case tuxape::Fdc::View::Stage::ReadId: stage = QStringLiteral("read_id"); break;
        case tuxape::Fdc::View::Stage::FormatIndex: stage = QStringLiteral("format_index"); break;
        case tuxape::Fdc::View::Stage::FormatIds: stage = QStringLiteral("format_ids"); break;
        case tuxape::Fdc::View::Stage::Finish: stage = QStringLiteral("finish"); break;
        case tuxape::Fdc::View::Stage::None: break;
        }
        o.insert(QStringLiteral("stage"), stage);
        o.insert(QStringLiteral("reading"), view.reading);
        QJsonArray command;
        for (int i = 0; i < std::min(view.commandLength, 9); ++i)
            command.append(static_cast<int>(view.command[i]));
        o.insert(QStringLiteral("command"), command);
        o.insert(QStringLiteral("command_name"),
                 view.commandLength > 0 ? FdcDialog::commandName(view.command[0]) : QString());
        o.insert(QStringLiteral("command_length"), view.commandLength);
        o.insert(QStringLiteral("command_count"), view.commandCount);
        QJsonArray result;
        for (int i = 0; i < std::min(view.resultLength, 7); ++i)
            result.append(static_cast<int>(view.result[i]));
        o.insert(QStringLiteral("result"), result);
        o.insert(QStringLiteral("result_length"), view.resultLength);
        o.insert(QStringLiteral("result_count"), view.resultCount);
        o.insert(QStringLiteral("unit"), view.unit);
        o.insert(QStringLiteral("head"), view.head);
        o.insert(QStringLiteral("c"), static_cast<int>(view.c));
        o.insert(QStringLiteral("h"), static_cast<int>(view.h));
        o.insert(QStringLiteral("r"), static_cast<int>(view.r));
        o.insert(QStringLiteral("n"), static_cast<int>(view.n));
        o.insert(QStringLiteral("st0"), static_cast<int>(view.st0));
        o.insert(QStringLiteral("st1"), static_cast<int>(view.st1));
        o.insert(QStringLiteral("st2"), static_cast<int>(view.st2));
        o.insert(QStringLiteral("st3"), static_cast<int>(view.st3));
        o.insert(QStringLiteral("have_st3"), view.haveSt3);
        o.insert(QStringLiteral("specified"), view.specified);
        QJsonArray specify;
        specify.append(static_cast<int>(view.specify[0]));
        specify.append(static_cast<int>(view.specify[1]));
        o.insert(QStringLiteral("specify"), specify);
        o.insert(QStringLiteral("transferred"), view.transferred);
        o.insert(QStringLiteral("transfer_length"), view.transferLength);
        o.insert(QStringLiteral("byte_age"), static_cast<double>(view.byteAge));
        o.insert(QStringLiteral("until_event"), static_cast<double>(view.untilEvent));
        o.insert(QStringLiteral("motor"), view.motor);
        o.insert(QStringLiteral("motor_on_for"), static_cast<double>(view.motorOnFor));
        o.insert(QStringLiteral("position"), view.position);
        o.insert(QStringLiteral("fast"), view.fast);
        o.insert(QStringLiteral("four_drives"), view.fourDrives);
        o.insert(QStringLiteral("commands_given"), static_cast<double>(fdc.commandsGiven()));
        QJsonArray units;
        for (int i = 0; i < tuxape::Fdc::kDrives; ++i) {
            const tuxape::Fdc::View::Unit& unit = view.units[i];
            QJsonObject u;
            u.insert(QStringLiteral("present_cylinder"), static_cast<int>(unit.presentCylinder));
            u.insert(QStringLiteral("seeking"), unit.seeking);
            u.insert(QStringLiteral("seek_left"), static_cast<double>(unit.seekLeft));
            u.insert(QStringLiteral("interrupt_pending"), unit.interruptPending);
            u.insert(QStringLiteral("interrupt_status"), static_cast<int>(unit.interruptStatus));
            units.append(u);
        }
        o.insert(QStringLiteral("units"), units);
        QJsonArray drives;
        for (int i = 0; i < tuxape::Fdc::kDrives; ++i) {
            const tuxape::Fdc::View::DriveState& d = view.drives[i];
            QJsonObject drive;
            drive.insert(QStringLiteral("disc"), d.disc);
            drive.insert(QStringLiteral("write_protected"), d.writeProtected);
            drive.insert(QStringLiteral("cylinder"), d.cylinder);
            drive.insert(QStringLiteral("cylinders"), d.cylinders);
            drive.insert(QStringLiteral("sides"), d.sides);
            drive.insert(QStringLiteral("sectors"), d.sectors);
            drive.insert(QStringLiteral("sector_under"), d.sectorUnder);
            drives.append(drive);
        }
        o.insert(QStringLiteral("drives"), drives);
    });
    return o;
}

QJsonObject fdcLogJson(Emulator* emulator)
{
    QJsonObject o;
    QJsonArray commands;
    emulator->withMachine([&](tuxape::Cpc& cpc) {
        const tuxape::Fdc& fdc = cpc.fdc();
        for (const tuxape::Fdc::LoggedCommand& logged : fdc.log()) {
            QJsonObject item;
            item.insert(QStringLiteral("start"), static_cast<double>(logged.start));
            item.insert(QStringLiteral("end"), static_cast<double>(logged.end));
            QJsonArray command;
            for (int i = 0; i < std::min<int>(logged.length, 9); ++i)
                command.append(static_cast<int>(logged.command[i]));
            item.insert(QStringLiteral("command"), command);
            item.insert(QStringLiteral("command_length"), static_cast<int>(logged.length));
            item.insert(QStringLiteral("command_name"),
                        logged.length > 0 ? FdcDialog::commandName(logged.command[0]) : QString());
            if (logged.length > 0) {
                QJsonArray fields;
                for (const QString& field : FdcDialog::commandFields(logged.command[0], logged.length))
                    fields.append(field);
                item.insert(QStringLiteral("fields"), fields);
            }
            QJsonArray result;
            for (int i = 0; i < std::min<int>(logged.resultLength, 7); ++i)
                result.append(static_cast<int>(logged.result[i]));
            item.insert(QStringLiteral("result"), result);
            item.insert(QStringLiteral("result_length"), static_cast<int>(logged.resultLength));
            item.insert(QStringLiteral("bytes"), static_cast<double>(logged.bytes));
            item.insert(QStringLiteral("finished"), logged.finished);
            commands.append(item);
        }
        o.insert(QStringLiteral("commands_given"), static_cast<double>(fdc.commandsGiven()));
    });
    o.insert(QStringLiteral("commands"), commands);
    return o;
}

QJsonArray dataAreasJson(DebuggerDialog* debugger)
{
    QJsonArray areas;
    if (!debugger)
        return areas;
    for (const DisassemblyView::DataArea& area : debugger->dataAreas()) {
        QJsonObject item;
        item.insert(QStringLiteral("start"), static_cast<int>(area.start));
        item.insert(QStringLiteral("size"), area.size);
        item.insert(QStringLiteral("words"), area.words);
        item.insert(QStringLiteral("labels"), area.labels);
        areas.append(item);
    }
    return areas;
}

QJsonObject windowOptionsJson(const Settings::WindowOptions& options)
{
    QJsonObject o;
    o.insert(QStringLiteral("half_size"), options.halfSize);
    o.insert(QStringLiteral("render_both_lines"), options.renderBothLines);
    o.insert(QStringLiteral("hide_mouse"), options.hideMouse);
    o.insert(QStringLiteral("hide_panel"), options.hidePanel);
    o.insert(QStringLiteral("hide_menus"), options.hideMenus);
    o.insert(QStringLiteral("no_right_click"), options.noRightClick);
    return o;
}

QString printerModeName(int mode)
{
    switch (mode) {
    case Settings::PrinterDisabled: return QStringLiteral("disabled");
    case Settings::PrinterDigiblaster: return QStringLiteral("digiblaster");
    case Settings::PrinterHost: return QStringLiteral("dmp2000");
    case Settings::PrinterFile: return QStringLiteral("file");
    case Settings::PrinterAssembler: return QStringLiteral("assembler");
    }
    return QStringLiteral("disabled");
}

QString dmpPaperName(int paper)
{
    switch (paper) {
    case Settings::Dmp2000FanFold11: return QStringLiteral("fanfold11");
    case Settings::Dmp2000FanFold12: return QStringLiteral("fanfold12");
    case Settings::Dmp2000A4: break;
    }
    return QStringLiteral("a4");
}

QJsonObject settingsJson(const Settings& settings)
{
    QJsonObject o;
    o.insert(QStringLiteral("crtc_type"), settings.crtcType);
    o.insert(QStringLiteral("fast_disc"), settings.fastDisc);
    o.insert(QStringLiteral("four_drives"), settings.fourDrives);
    o.insert(QStringLiteral("gotek_drive"), settings.gotekDrive);
    o.insert(QStringLiteral("gotek_key"), settings.gotekKey);
    o.insert(QStringLiteral("speed_percent"), settings.speedPercent);
    o.insert(QStringLiteral("turbo"), settings.turbo);
    o.insert(QStringLiteral("plus_ppi"), settings.plusPpi);
    o.insert(QStringLiteral("display_every"), settings.displayEvery);
    o.insert(QStringLiteral("display_every_frames"), settings.displayEveryFrames);
    o.insert(QStringLiteral("machine"), machineJson(settings.machine));
    o.insert(QStringLiteral("rom_folder"), settings.romFolder);
    o.insert(QStringLiteral("monitor_type"), settings.monitorType);
    o.insert(QStringLiteral("brightness"), settings.brightness);
    o.insert(QStringLiteral("vertical_hold"), settings.verticalHold);
    o.insert(QStringLiteral("linear_palette"), settings.linearPalette);
    o.insert(QStringLiteral("pal_emulation"), settings.palEmulation);
    o.insert(QStringLiteral("crt_shader"), settings.crtShader);
    o.insert(QStringLiteral("whole_raster"), settings.wholeRaster);
    o.insert(QStringLiteral("display_sync"), settings.displaySync);
    o.insert(QStringLiteral("welcome_picture"), settings.welcomePicture);
    o.insert(QStringLiteral("screenshot_on_flyback"), settings.screenshotOnFlyback);
    o.insert(QStringLiteral("drive_led"), settings.driveLed);
    o.insert(QStringLiteral("show_drive_cylinders"), settings.showDriveCylinders);
    o.insert(QStringLiteral("keys_on_screen"), settings.keysOnScreen);
    o.insert(QStringLiteral("keys_corner"), settings.keysCorner);
    o.insert(QStringLiteral("keys_large"), settings.keysLarge);
    o.insert(QStringLiteral("windowed"), windowOptionsJson(settings.windowed));
    o.insert(QStringLiteral("full_screen"), windowOptionsJson(settings.fullScreen));
    o.insert(QStringLiteral("sound_on"), settings.soundOn);
    o.insert(QStringLiteral("sound_rate"), settings.soundRate);
    o.insert(QStringLiteral("sound_16bit"), settings.sound16Bit);
    o.insert(QStringLiteral("sound_stereo"), settings.soundStereo);
    o.insert(QStringLiteral("sound_volume"), settings.soundVolume);
    o.insert(QStringLiteral("noise_volume"), settings.noiseVolume);
    o.insert(QStringLiteral("tape_sounds"), settings.tapeSounds);
    o.insert(QStringLiteral("disc_sounds"), settings.discSounds);
    o.insert(QStringLiteral("keyboard_sounds"), settings.keyboardSounds);
    o.insert(QStringLiteral("printer_sounds"), settings.printerSounds);
    o.insert(QStringLiteral("am_drum"), settings.amDrum);
    o.insert(QStringLiteral("printer_mode"), printerModeName(settings.printerMode));
    o.insert(QStringLiteral("printer_file"), settings.printerFile);
    QJsonObject dmp;
    dmp.insert(QStringLiteral("ds1"), settings.dmp2000Ds1);
    dmp.insert(QStringLiteral("ds2"), settings.dmp2000Ds2);
    dmp.insert(QStringLiteral("paper"), dmpPaperName(settings.dmp2000Paper));
    dmp.insert(QStringLiteral("lever"), settings.dmp2000Lever);
    dmp.insert(QStringLiteral("impression"), settings.dmp2000Impression());
    o.insert(QStringLiteral("dmp2000"), dmp);
    o.insert(QStringLiteral("joystick"), settings.joystick);
    o.insert(QStringLiteral("amx_mouse"), settings.amxMouse);
    o.insert(QStringLiteral("keyboard_file"), settings.keyboardFile);
    o.insert(QStringLiteral("screenshot_half_size"), settings.screenshotHalfSize);
    o.insert(QStringLiteral("screenshot_half_height"), settings.screenshotHalfHeight);
    o.insert(QStringLiteral("screenshot_folder"), settings.screenshotFolder);
    QJsonArray folders;
    for (const QString& folder : settings.libraryFolders)
        folders.append(folder);
    o.insert(QStringLiteral("library_folders"), folders);
    o.insert(QStringLiteral("library_thumbnail_view"), settings.libraryThumbnailView);
    o.insert(QStringLiteral("library_thumbnail_size"), settings.libraryThumbnailSize);
    o.insert(QStringLiteral("dark_theme"), settings.darkTheme);
    o.insert(QStringLiteral("follow_system_theme"), settings.followSystemTheme);
    o.insert(QStringLiteral("language"), settings.language);
    QJsonArray disabled;
    for (const QString& id : settings.disabledPlugins)
        disabled.append(id);
    o.insert(QStringLiteral("disabled_plugins"), disabled);
    QJsonObject assembler;
    assembler.insert(QStringLiteral("library_path"), settings.assemblerLibraryPath);
    assembler.insert(QStringLiteral("push_pc_on_run"), settings.assemblerPushPc);
    assembler.insert(QStringLiteral("hide_output"), settings.assemblerHideOutput);
    o.insert(QStringLiteral("assembler"), assembler);
    o.insert(QStringLiteral("debugger_hide_on_run"), settings.debuggerHideOnRun);
    o.insert(QStringLiteral("debugger_real_time"), settings.debuggerRealTime);
    o.insert(QStringLiteral("mcp_enabled"), settings.mcpEnabled);
    o.insert(QStringLiteral("settings_file"), Settings::file());
    return o;
}

QJsonObject profileJson(const QFileInfo& file, const QString& builtInFolder, const QString& userFolder)
{
    QJsonObject o;
    o.insert(QStringLiteral("name"), file.completeBaseName());
    o.insert(QStringLiteral("file_name"), file.fileName());
    o.insert(QStringLiteral("path"), file.absoluteFilePath());
    o.insert(QStringLiteral("built_in"), QDir(file.absolutePath()) == QDir(builtInFolder));
    o.insert(QStringLiteral("user"), QDir(file.absolutePath()) == QDir(userFolder));
    o.insert(QStringLiteral("usable"), Settings::profileUsable(file.absoluteFilePath()));
    return o;
}

QJsonObject pluginJson(const PluginInfo& info)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), info.id);
    o.insert(QStringLiteral("name"), info.name);
    o.insert(QStringLiteral("version"), info.version);
    o.insert(QStringLiteral("author"), info.author);
    o.insert(QStringLiteral("licence"), info.licence);
    o.insert(QStringLiteral("description"), info.description);
    o.insert(QStringLiteral("api"), info.api);
    QJsonArray platforms;
    for (const QString& platform : info.platforms)
        platforms.append(platform);
    o.insert(QStringLiteral("platforms"), platforms);
    o.insert(QStringLiteral("library"), info.library);
    o.insert(QStringLiteral("folder"), info.folder);
    o.insert(QStringLiteral("enabled"), info.enabled);
    o.insert(QStringLiteral("loaded"), info.loaded);
    o.insert(QStringLiteral("problem"), info.problem);
    QString seal = QStringLiteral("unsigned");
    switch (info.seal) {
    case PluginInfo::Seal::Trusted: seal = QStringLiteral("trusted"); break;
    case PluginInfo::Seal::Unknown: seal = QStringLiteral("unknown"); break;
    case PluginInfo::Seal::Broken: seal = QStringLiteral("broken"); break;
    case PluginInfo::Seal::Unsigned: break;
    }
    o.insert(QStringLiteral("seal"), seal);
    o.insert(QStringLiteral("signer"), info.signer);
    o.insert(QStringLiteral("allowed"), info.allowed);
    o.insert(QStringLiteral("waits_for_consent"), info.waitsForConsent);
    return o;
}

}  // namespace

QJsonObject McpServer::runHwTool(const QString& name, const QJsonObject& raw, bool& found)
{
    Args args{raw};
    Emulator* emulator = window_->emulator_;
    DiscManager* discs = window_->discs_;

    if (name == QLatin1String("cartridge_insert")) {
        found = true;
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        const QString insertError = window_->insertCartridgeFileImpl(path, false);
        if (!insertError.isEmpty())
            return errorResult(insertError);
        const tuxape::MachineConfig config = emulator->machine();
        QJsonObject o = machineJson(config);
        o.insert(QStringLiteral("inserted"), true);
        o.insert(QStringLiteral("path"), path);
        const auto data = tuxape::readFile(path.toStdString());
        if (const auto cartridge = data ? tuxape::Cartridge::parseCpr(*data) : std::nullopt)
            o.insert(QStringLiteral("pages"), cartridge->pages());
        return textResult(o);
    }
    if (name == QLatin1String("cartridge_eject")) {
        found = true;
        const QString error = window_->ejectCartridgeImpl(false);
        if (!error.isEmpty())
            return errorResult(error);
        QJsonObject o = machineJson(emulator->machine());
        o.insert(QStringLiteral("ejected"), true);
        return textResult(o);
    }
    if (name == QLatin1String("machine_configure")) {
        found = true;
        QString error;
        const QString modelText = args.requireString("model", error);
        if (!error.isEmpty())
            return errorResult(error);
        const QString modelKey = modelText.trimmed().toLower();
        tuxape::CpcModel model = tuxape::CpcModel::Cpc6128;
        if (modelKey == QLatin1String("cpc464"))
            model = tuxape::CpcModel::Cpc464;
        else if (modelKey == QLatin1String("cpc664"))
            model = tuxape::CpcModel::Cpc664;
        else if (modelKey == QLatin1String("cpc6128"))
            model = tuxape::CpcModel::Cpc6128;
        else if (modelKey == QLatin1String("plus464"))
            model = tuxape::CpcModel::Plus464;
        else if (modelKey == QLatin1String("plus6128"))
            model = tuxape::CpcModel::Plus6128;
        else
            return errorResult(QStringLiteral("Unknown model '%1'").arg(modelText));
        tuxape::MachineConfig config = tuxape::stockMachine(model);
        if (args.has("ram")) {
            const QString ram = args.str("ram").trimmed().toLower();
            if (ram == QLatin1String("64k"))
                config.ram = tuxape::RamExpansion::None;
            else if (ram == QLatin1String("128k"))
                config.ram = tuxape::RamExpansion::Internal;
            else if (ram == QLatin1String("256k"))
                config.ram = tuxape::RamExpansion::Dk256;
            else if (ram == QLatin1String("4m"))
                config.ram = tuxape::RamExpansion::Yarek4M;
            else
                return errorResult(QStringLiteral("Unknown ram '%1'").arg(args.str("ram")));
        }
        if (args.has("silicon_disc")) config.siliconDisc = args.boolean("silicon_disc");
        if (args.has("lower_rom")) config.lowerRom = args.str("lower_rom").toStdString();
        if (args.has("upper_roms")) {
            if (!args.value("upper_roms").isArray())
                return errorResult(QStringLiteral("Argument 'upper_roms' must be an array"));
            const QJsonArray roms = args.value("upper_roms").toArray();
            if (roms.size() > static_cast<int>(config.upperRoms.size()))
                return errorResult(QStringLiteral("'upper_roms' has at most 32 entries"));
            for (std::string& rom : config.upperRoms)
                rom.clear();
            for (int i = 0; i < roms.size(); ++i) {
                if (!roms[i].isString())
                    return errorResult(QStringLiteral("'upper_roms' entries must be strings"));
                config.upperRoms[static_cast<size_t>(i)] = roms[i].toString().toStdString();
            }
        }
        if (args.has("rom32")) config.rom32 = args.boolean("rom32");
        if (args.has("disable_all_roms")) config.disableAllRoms = args.boolean("disable_all_roms");
        if (args.has("only_lower0_and7")) config.onlyLower0And7 = args.boolean("only_lower0_and7");
        if (args.has("cartridge")) config.cartridge = args.str("cartridge").toStdString();
        if (args.has("cartridge_enabled")) config.cartridgeEnabled = args.boolean("cartridge_enabled");
        if (args.has("plus")) config.plus = args.boolean("plus");
        if (args.has("large_cartridges")) config.largeCartridges = args.boolean("large_cartridges");
        if (args.has("c4cpc")) config.c4cpc = args.boolean("c4cpc");
        if (args.has("c4cpc_card")) config.c4cpcCard = args.str("c4cpc_card").toStdString();
        if (args.has("c4cpc_switches"))
            config.c4cpcSwitches = std::clamp(args.integer("c4cpc_switches", 15), 0, 15);
        if (args.has("multiface_rom")) config.multifaceRom = args.str("multiface_rom").toStdString();
        if (args.has("multiface_enabled")) config.multifaceEnabled = args.boolean("multiface_enabled");
        if (args.has("cards")) {
            if (!args.value("cards").isArray())
                return errorResult(QStringLiteral("Argument 'cards' must be an array"));
            const QJsonArray cards = args.value("cards").toArray();
            if (cards.size() > tuxape::kCardPlaces)
                return errorResult(QStringLiteral("'cards' has at most 4 entries"));
            for (auto& slot : config.cards)
                slot = tuxape::Card::None;
            for (int i = 0; i < cards.size(); ++i) {
                if (!cards[i].isString())
                    return errorResult(QStringLiteral("'cards' entries must be strings"));
                bool ok = false;
                const tuxape::Card card = parseCard(cards[i].toString(), ok);
                if (!ok)
                    return errorResult(QStringLiteral("Unknown card '%1'").arg(cards[i].toString()));
                config.cards[static_cast<size_t>(i)] = card;
            }
        }
        if (args.has("xmem_switches")) {
            if (!args.value("xmem_switches").isObject())
                return errorResult(QStringLiteral("Argument 'xmem_switches' must be an object"));
            const Args switches{QJsonObject{args.value("xmem_switches").toObject()}};
            if (switches.has("ram6128")) config.xmem.ram6128 = switches.boolean("ram6128");
            if (switches.has("boot_rom")) config.xmem.bootRom = switches.boolean("boot_rom");
            if (switches.has("rom_free")) config.xmem.romFree = switches.boolean("rom_free");
            if (switches.has("read_rom")) config.xmem.readRom = switches.boolean("read_rom");
        }
        if (args.has("xmem_flash")) config.xmemFlash = QDir::toNativeSeparators(args.str("xmem_flash")).toStdString();
        if (args.has("xmass_disc")) config.xmassDisc = QDir::toNativeSeparators(args.str("xmass_disc")).toStdString();
        if (args.has("dandanator_file"))
            config.dandanatorFile = QDir::toNativeSeparators(args.str("dandanator_file")).toStdString();
        if (args.has("dandanator_boot")) {
            if (!parseDandanatorBoot(args.str("dandanator_boot"), config.dandanatorBoot))
                return errorResult(QStringLiteral("Unknown dandanator_boot '%1'").arg(args.str("dandanator_boot")));
        }
        const bool plusModel = model == tuxape::CpcModel::Plus464 || model == tuxape::CpcModel::Plus6128;
        Settings settings = window_->settings_;
        settings.machine = config;
        if (plusModel)
            settings.crtcType = static_cast<int>(tuxape::CrtcType::AsicPlus);
        else if (settings.crtcType == static_cast<int>(tuxape::CrtcType::AsicPlus))
            settings.crtcType = static_cast<int>(tuxape::CrtcType::HD6845S);
        QString setupError = emulator->setupMachine(config, true);
        window_->settings_ = settings;
        emulator->setCrtcType(static_cast<tuxape::CrtcType>(settings.crtcType));
        window_->updateCartridgeActions();
        if (!window_->settings_.save()) {
            const QString saveError = QStringLiteral("Cannot save the settings to %1")
                                          .arg(QDir::toNativeSeparators(Settings::file()));
            if (setupError.isEmpty())
                setupError = saveError;
        }
        if (!setupError.isEmpty())
            return errorResult(setupError);
        QJsonObject o = machineJson(emulator->machine());
        o.insert(QStringLiteral("configured"), true);
        o.insert(QStringLiteral("crtc_type"), settings.crtcType);
        return textResult(o);
    }
    if (name == QLatin1String("c4cpc_config")) {
        found = true;
        const bool fitted = args.boolean("fitted", true);
        const tuxape::MachineConfig current = emulator->machine();
        const QString card = args.has("card") ? args.str("card") : QString::fromStdString(current.c4cpcCard);
        const int switches = args.has("switches") ? args.integer("switches", current.c4cpcSwitches)
                                                  : current.c4cpcSwitches;
        const QString error = window_->setC4cpcImpl(fitted, card, switches, false);
        if (!error.isEmpty())
            return errorResult(error);
        QJsonObject o = machineJson(emulator->machine());
        o.insert(QStringLiteral("fitted"), emulator->machine().c4cpc);
        o.insert(QStringLiteral("loaded"), emulator->withMachine([](tuxape::Cpc& cpc) {
            return cpc.c4cpc() ? QString::fromStdString(cpc.c4cpc()->loaded()) : QString();
        }));
        return textResult(o);
    }
    if (name == QLatin1String("dandanator_config")) {
        found = true;
        if (!args.has("file") && !args.has("boot") && !args.has("place"))
            return errorResult(QStringLiteral("Give 'file', 'boot' or 'place'"));
        tuxape::MachineConfig config = emulator->machine();
        int place = -1;
        if (args.has("place")) {
            place = args.integer("place", -1);
            if (place < 0 || place >= tuxape::kCardPlaces)
                return errorResult(QStringLiteral("Argument 'place' must be 0 to 3"));
        }
        if (args.has("file")) {
            const QString fileText = args.str("file").trimmed();
            if (!fileText.isEmpty()) {
                if (!QFileInfo(fileText).isFile())
                    return errorResult(QStringLiteral("%1 is not there").arg(QDir::toNativeSeparators(fileText)));
                if (place >= 0) {
                    config.cards[static_cast<size_t>(place)] = tuxape::Card::Dandanator;
                } else if (!config.hasCard(tuxape::Card::Dandanator)) {
                    const auto free = std::find(config.cards.begin(), config.cards.end(), tuxape::Card::None);
                    if (free == config.cards.end())
                        return errorResult(QStringLiteral("The four expansion port places are taken"));
                    *free = tuxape::Card::Dandanator;
                }
                config.dandanatorFile = QDir::toNativeSeparators(fileText).toStdString();
            } else {
                config.dandanatorFile.clear();
                if (place >= 0)
                    config.cards[static_cast<size_t>(place)] = tuxape::Card::None;
            }
        } else if (place >= 0) {
            config.cards[static_cast<size_t>(place)] = tuxape::Card::Dandanator;
        }
        if (args.has("boot")) {
            if (!parseDandanatorBoot(args.str("boot"), config.dandanatorBoot))
                return errorResult(QStringLiteral("Unknown boot '%1'").arg(args.str("boot")));
        }
        const QString chosenFile = QString::fromStdString(config.dandanatorFile);
        if (!chosenFile.isEmpty() && QFileInfo(chosenFile).size() > static_cast<qint64>(tuxape::Dandanator::kSize))
            return errorResult(QStringLiteral("The Dandanator file is larger than 512K"));
        const QString setupError = emulator->setupMachine(config, true);
        Settings settings = window_->settings_;
        settings.machine = config;
        window_->settings_ = settings;
        window_->updateCartridgeActions();
        if (!window_->settings_.save() && setupError.isEmpty())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        if (!setupError.isEmpty())
            return errorResult(setupError);
        QJsonObject o = machineJson(emulator->machine());
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            if (const tuxape::Dandanator* d = cpc.dandanator()) {
                QJsonObject state;
                const tuxape::Dandanator::State st = d->state();
                QJsonArray slot{static_cast<int>(st.slot[0]), static_cast<int>(st.slot[1])};
                QJsonArray shown{st.shown[0], st.shown[1]};
                QJsonArray high{st.high[0], st.high[1]};
                state.insert(QStringLiteral("slot"), slot);
                state.insert(QStringLiteral("shown"), shown);
                state.insert(QStringLiteral("high"), high);
                state.insert(QStringLiteral("follow_rom"), st.followRom);
                state.insert(QStringLiteral("follow_slot"), static_cast<int>(st.followSlot));
                state.insert(QStringLiteral("commands_off"), st.commandsOff);
                state.insert(QStringLiteral("waiting_ret"), st.waitingRet);
                state.insert(QStringLiteral("flash_writes"), st.flashWrites);
                state.insert(QStringLiteral("serial_in"), st.serialIn);
                state.insert(QStringLiteral("serial_out"), st.serialOut);
                o.insert(QStringLiteral("state"), state);
                o.insert(QStringLiteral("present"), true);
                o.insert(QStringLiteral("flash_bytes"), static_cast<int>(d->flash().size()));
                o.insert(QStringLiteral("changed"), d->changed());
            } else {
                o.insert(QStringLiteral("present"), false);
            }
        });
        return textResult(o);
    }
    if (name == QLatin1String("xmem_write_roms")) {
        found = true;
        if (!args.value("roms").isArray())
            return errorResult(QStringLiteral("Argument 'roms' must be an array"));
        const QJsonArray roms = args.value("roms").toArray();
        if (roms.isEmpty())
            return errorResult(QStringLiteral("'roms' must not be empty"));
        std::map<int, QByteArray> writes;
        for (const QJsonValue& value : roms) {
            if (!value.isObject())
                return errorResult(QStringLiteral("Each entry of 'roms' must be an object"));
            const Args rom{value.toObject()};
            if (!rom.has("place"))
                return errorResult(QStringLiteral("Each ROM needs a 'place'"));
            const int place = rom.integer("place", -1);
            if (place < 0 || place >= tuxape::Xmem::kRoms)
                return errorResult(QStringLiteral("ROM place must be 0 to 31"));
            QByteArray bytes;
            QString error;
            if (!bytesFromArgs(rom, bytes, error))
                return errorResult(error);
            if (bytes.size() > tuxape::Xmem::kRomSize)
                return errorResult(QStringLiteral("ROM for place %1 is larger than 16K").arg(place));
            writes[place] = bytes;
        }
        QString file = args.has("file") ? args.str("file").trimmed()
                                        : QString::fromStdString(window_->settings_.machine.xmemFlash);
        if (file.isEmpty())
            return errorResult(QStringLiteral("No X-MEM flash file configured; give 'file'"));
        if (!emulator->writeXmemRoms(writes, file))
            return errorResult(QStringLiteral("Cannot write the X-MEM flash memory to %1")
                                   .arg(QDir::toNativeSeparators(file)));
        if (args.has("file") && window_->settings_.machine.xmemFlash != file.toStdString()) {
            window_->settings_.machine.xmemFlash = file.toStdString();
            if (!window_->settings_.save())
                return errorResult(QStringLiteral("Cannot save the settings to %1")
                                       .arg(QDir::toNativeSeparators(Settings::file())));
        }
        QJsonObject o;
        QJsonArray places;
        for (const auto& [place, bytes] : writes) {
            QJsonObject item;
            item.insert(QStringLiteral("place"), place);
            item.insert(QStringLiteral("bytes"), static_cast<int>(bytes.size()));
            places.append(item);
        }
        o.insert(QStringLiteral("places"), places);
        o.insert(QStringLiteral("file"), file);
        o.insert(QStringLiteral("written"), true);
        return textResult(o);
    }
    if (name == QLatin1String("xmem_flash_info")) {
        found = true;
        QString file = args.has("file") ? args.str("file").trimmed()
                                        : QString::fromStdString(window_->settings_.machine.xmemFlash);
        bool cardPresent = false;
        bool changed = false;
        QByteArray flash;
        tuxape::Xmem::Switches switches = window_->settings_.machine.xmem;
        bool switchesFromCard = false;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            if (const tuxape::Xmem* card = cpc.xmem()) {
                cardPresent = true;
                changed = card->changed();
                switches = card->switches();
                switchesFromCard = true;
                const auto bytes = card->flash();
                flash = QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
            }
        });
        bool fileExists = false;
        if (!cardPresent && !file.isEmpty()) {
            if (const auto bytes = tuxape::readFile(file.toStdString())) {
                fileExists = true;
                static constexpr size_t kFlash = tuxape::Xmem::kFlashSize;
                const std::vector<uint8_t> padded = [&] {
                    std::vector<uint8_t> out(bytes->begin(), bytes->begin() + static_cast<std::ptrdiff_t>(std::min(bytes->size(), kFlash)));
                    out.resize(kFlash, 0xFF);
                    return out;
                }();
                flash = QByteArray(reinterpret_cast<const char*>(padded.data()), static_cast<qsizetype>(padded.size()));
            } else if (!file.isEmpty()) {
                return errorResult(QStringLiteral("Cannot read the X-MEM flash file %1")
                                       .arg(QDir::toNativeSeparators(file)));
            }
        }
        tuxape::Xmem view;
        view.setFlash({reinterpret_cast<const uint8_t*>(flash.constData()), static_cast<size_t>(flash.size())});
        QJsonObject o;
        o.insert(QStringLiteral("card_present"), cardPresent);
        o.insert(QStringLiteral("file"), file);
        o.insert(QStringLiteral("file_exists"), cardPresent || fileExists);
        o.insert(QStringLiteral("flash_bytes"), flash.size());
        o.insert(QStringLiteral("changed"), changed);
        QJsonObject sw;
        sw.insert(QStringLiteral("ram6128"), switches.ram6128);
        sw.insert(QStringLiteral("boot_rom"), switches.bootRom);
        sw.insert(QStringLiteral("rom_free"), switches.romFree);
        sw.insert(QStringLiteral("read_rom"), switches.readRom);
        o.insert(QStringLiteral("switches"), sw);
        o.insert(QStringLiteral("switches_from_card"), switchesFromCard);
        QJsonArray roms;
        for (int place = 0; place < tuxape::Xmem::kRoms; ++place) {
            const tuxape::Xmem::RomInfo info = view.romInfo(place);
            QJsonObject item;
            item.insert(QStringLiteral("place"), place);
            item.insert(QStringLiteral("present"), info.present);
            item.insert(QStringLiteral("firmware"), info.firmware);
            item.insert(QStringLiteral("kind"), static_cast<int>(info.kind));
            item.insert(QStringLiteral("mark"), static_cast<int>(info.mark));
            item.insert(QStringLiteral("version"), static_cast<int>(info.version));
            item.insert(QStringLiteral("modification"), static_cast<int>(info.modification));
            item.insert(QStringLiteral("name"), QString::fromStdString(info.name));
            roms.append(item);
        }
        o.insert(QStringLiteral("roms"), roms);
        return textResult(o);
    }
    if (name == QLatin1String("gotek_status")) {
        found = true;
        return textResult(gotekJson(discs));
    }
    if (name == QLatin1String("gotek_set_drive")) {
        found = true;
        QString error;
        const QString driveText = args.requireString("drive", error);
        if (!error.isEmpty())
            return errorResult(error);
        int drive = -1;
        const QString lower = driveText.trimmed().toLower();
        if (lower == QLatin1String("none") || lower == QLatin1String("-1") || lower.isEmpty()) {
            drive = -1;
        } else {
            Args driveArgs;
            driveArgs.o.insert(QStringLiteral("drive"), driveText);
            drive = driveArg(driveArgs, error);
            if (drive < 0)
                return errorResult(error);
            if (drive >= discs->drives())
                return errorResult(QStringLiteral("Drive %1 is not enabled").arg(QChar('A' + drive)));
            const DiscManager::Info info = discs->info(drive);
            if (info.present && info.modified && !info.readOnly)
                return errorResult(QStringLiteral("The disc in drive %1: has unsaved changes").arg(QChar('A' + drive)));
        }
        discs->setGotek(drive);
        window_->settings_.gotekDrive = drive;
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        if (window_->gotekBox_)
            window_->updateGotek();
        QJsonObject o = gotekJson(discs);
        o.insert(QStringLiteral("updated"), true);
        return textResult(o);
    }
    if (name == QLatin1String("gotek_set_key")) {
        found = true;
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        const QString trimmed = path.trimmed();
        if (!trimmed.isEmpty() && !QDir(trimmed).exists())
            return errorResult(QStringLiteral("%1 is not a folder").arg(QDir::toNativeSeparators(trimmed)));
        const QString keyError = discs->setGotekKey(trimmed);
        if (!keyError.isEmpty())
            return errorResult(keyError);
        window_->settings_.gotekKey = trimmed;
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        if (window_->gotekBox_)
            window_->updateGotek();
        QJsonObject o = gotekJson(discs);
        o.insert(QStringLiteral("updated"), true);
        return textResult(o);
    }
    if (name == QLatin1String("gotek_press")) {
        found = true;
        const QString button = args.str("buttons").trimmed().toLower();
        int value = 0;
        if (button == QLatin1String("left"))
            value = 1;
        else if (button == QLatin1String("right"))
            value = 2;
        else if (button == QLatin1String("both"))
            value = 3;
        else
            return errorResult(QStringLiteral("Unknown button '%1'").arg(args.str("buttons")));
        if (discs->gotekDrive() < 0)
            return errorResult(QStringLiteral("No Gotek is fitted"));
        discs->pressGotek(value);
        return textResult(gotekJson(discs));
    }

    // ---- diagnostics ----
    if (name == QLatin1String("crtc_registers")) {
        found = true;
        return textResult(crtcJson(emulator));
    }
    if (name == QLatin1String("asic_registers")) {
        found = true;
        return textResult(asicJson(emulator));
    }
    if (name == QLatin1String("fdc_status")) {
        found = true;
        return textResult(fdcStatusJson(emulator));
    }
    if (name == QLatin1String("fdc_log")) {
        found = true;
        return textResult(fdcLogJson(emulator));
    }
    if (name == QLatin1String("timers_list")) {
        found = true;
        QJsonArray timers;
        for (const Emulator::TimerState& timer : emulator->timers()) {
            QJsonObject item;
            item.insert(QStringLiteral("id"), timer.id);
            item.insert(QStringLiteral("count"), static_cast<double>(timer.count));
            item.insert(QStringLiteral("last"), static_cast<double>(timer.last));
            item.insert(QStringLiteral("least"), static_cast<double>(timer.least));
            item.insert(QStringLiteral("most"), static_cast<double>(timer.most));
            item.insert(QStringLiteral("total"), static_cast<double>(timer.total));
            item.insert(QStringLiteral("average"),
                        timer.count ? static_cast<double>(timer.total) / static_cast<double>(timer.count) : 0.0);
            timers.append(item);
        }
        QJsonObject o;
        o.insert(QStringLiteral("timers"), timers);
        o.insert(QStringLiteral("count"), static_cast<int>(timers.size()));
        return textResult(o);
    }
    if (name == QLatin1String("timers_clear")) {
        found = true;
        const int cleared = static_cast<int>(emulator->timers().size());
        emulator->clearTimers();
        QJsonObject o;
        o.insert(QStringLiteral("cleared"), cleared);
        o.insert(QStringLiteral("timers"), QJsonArray());
        return textResult(o);
    }
    if (name == QLatin1String("memory_search")) {
        found = true;
        QByteArray pattern;
        QString error;
        if (!bytesFromArgs(args, pattern, error))
            return errorResult(error);
        if (pattern.isEmpty())
            return errorResult(QStringLiteral("Search pattern must not be empty"));
        uint32_t address = 0;
        if (args.has("address") && (!requireUInt(args, "address", address, error) || address > 0xFFFF))
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        const int length = args.integer("length", 65536);
        if (length < 1 || length > 65536 || address + static_cast<uint32_t>(length) > 0x10000)
            return errorResult(QStringLiteral("Length must be 1 to 65536 and fit in the 64K address space"));
        const int limit = std::clamp(args.integer("limit", 100), 1, 1000);
        const bool ram = args.boolean("ram", false);
        QByteArray region(static_cast<qsizetype>(length), '\0');
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            for (int i = 0; i < length; ++i) {
                const uint16_t at = static_cast<uint16_t>(address + static_cast<uint32_t>(i));
                region[i] = static_cast<char>(ram ? cpc.memory().readRam(at) : cpc.memory().read(at));
            }
        });
        QJsonArray matches;
        int total = 0;
        const int last = static_cast<int>(region.size()) - static_cast<int>(pattern.size());
        for (int i = 0; i <= last; ++i) {
            if (std::memcmp(region.constData() + i, pattern.constData(), static_cast<size_t>(pattern.size())) != 0)
                continue;
            ++total;
            if (matches.size() < limit) {
                const uint16_t at = static_cast<uint16_t>(address + static_cast<uint32_t>(i));
                QJsonObject item;
                item.insert(QStringLiteral("address"), static_cast<int>(at));
                item.insert(QStringLiteral("address_hex"),
                            QStringLiteral("0x%1").arg(at, 4, 16, QLatin1Char('0')).toUpper());
                matches.append(item);
            }
        }
        QJsonObject o;
        o.insert(QStringLiteral("address"), static_cast<int>(address));
        o.insert(QStringLiteral("length"), length);
        o.insert(QStringLiteral("ram"), ram);
        o.insert(QStringLiteral("pattern_hex"), hexBytes(pattern));
        o.insert(QStringLiteral("matches"), matches);
        o.insert(QStringLiteral("count"), total);
        o.insert(QStringLiteral("returned"), static_cast<int>(matches.size()));
        o.insert(QStringLiteral("truncated"), total > static_cast<int>(matches.size()));
        return textResult(o);
    }
    if (name == QLatin1String("memory_compare")) {
        found = true;
        uint32_t addressA = 0, addressB = 0;
        QString error;
        if (!requireUInt(args, "address_a", addressA, error) || addressA > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address 'address_a' must be 0 to 65535") : error);
        if (!requireUInt(args, "address_b", addressB, error) || addressB > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address 'address_b' must be 0 to 65535") : error);
        const int length = args.integer("length", 0);
        if (length < 1 || length > 65536 || addressA + static_cast<uint32_t>(length) > 0x10000
            || addressB + static_cast<uint32_t>(length) > 0x10000)
            return errorResult(QStringLiteral("Length must be 1 to 65536 and both ranges must fit in 64K"));
        const int limit = std::clamp(args.integer("limit", 100), 1, 1000);
        const bool ram = args.boolean("ram", false);
        const QByteArray a = emulator->withMachine([&](tuxape::Cpc& cpc) {
            QByteArray out(static_cast<qsizetype>(length), '\0');
            for (int i = 0; i < length; ++i)
                out[i] = static_cast<char>(ram ? cpc.memory().readRam(static_cast<uint16_t>(addressA + i))
                                               : cpc.memory().read(static_cast<uint16_t>(addressA + i)));
            return out;
        });
        const QByteArray b = emulator->withMachine([&](tuxape::Cpc& cpc) {
            QByteArray out(static_cast<qsizetype>(length), '\0');
            for (int i = 0; i < length; ++i)
                out[i] = static_cast<char>(ram ? cpc.memory().readRam(static_cast<uint16_t>(addressB + i))
                                               : cpc.memory().read(static_cast<uint16_t>(addressB + i)));
            return out;
        });
        QJsonArray differences;
        int count = 0;
        for (int i = 0; i < length; ++i) {
            if (a[i] == b[i])
                continue;
            ++count;
            if (differences.size() < limit) {
                QJsonObject item;
                item.insert(QStringLiteral("offset"), i);
                item.insert(QStringLiteral("address_a"), static_cast<int>(addressA + i));
                item.insert(QStringLiteral("address_b"), static_cast<int>(addressB + i));
                item.insert(QStringLiteral("byte_a"), static_cast<unsigned char>(a[i]));
                item.insert(QStringLiteral("byte_b"), static_cast<unsigned char>(b[i]));
                differences.append(item);
            }
        }
        QJsonObject o;
        o.insert(QStringLiteral("address_a"), static_cast<int>(addressA));
        o.insert(QStringLiteral("address_b"), static_cast<int>(addressB));
        o.insert(QStringLiteral("length"), length);
        o.insert(QStringLiteral("ram"), ram);
        o.insert(QStringLiteral("equal"), count == 0);
        o.insert(QStringLiteral("count"), count);
        o.insert(QStringLiteral("differences"), differences);
        o.insert(QStringLiteral("returned"), static_cast<int>(differences.size()));
        o.insert(QStringLiteral("truncated"), count > static_cast<int>(differences.size()));
        return textResult(o);
    }
    if (name == QLatin1String("memory_mark_data")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        const int length = args.integer("length", 0);
        if (length < 1 || length > 65536 || address + static_cast<uint32_t>(length) > 0x10000)
            return errorResult(QStringLiteral("Length must be 1 to 65536 and fit in the 64K address space"));
        const bool words = args.boolean("words", false);
        DebuggerDialog* debugger = window_->debuggerInstance();
        auto areas = debugger->dataAreas();
        const int from = static_cast<int>(address), end = from + length;
        std::erase_if(areas, [&](const DisassemblyView::DataArea& area) {
            return area.start < end && area.start + area.size > from;
        });
        DisassemblyView::DataArea area;
        area.start = static_cast<uint16_t>(from);
        area.size = end - from;
        area.words = words;
        area.labels = false;
        areas.push_back(area);
        std::sort(areas.begin(), areas.end(),
                  [](const DisassemblyView::DataArea& a, const DisassemblyView::DataArea& b) { return a.start < b.start; });
        debugger->setDataAreas(areas);
        QJsonObject o;
        o.insert(QStringLiteral("address"), from);
        o.insert(QStringLiteral("length"), length);
        o.insert(QStringLiteral("words"), words);
        o.insert(QStringLiteral("data_areas"), dataAreasJson(debugger));
        return textResult(o);
    }

    // ---- settings and profiles ----
    if (name == QLatin1String("settings_get")) {
        found = true;
        return textResult(settingsJson(window_->settings_));
    }
    if (name == QLatin1String("settings_update")) {
        found = true;
        Settings settings = window_->settings_;
        QStringList updated;
        const auto setBool = [&](const char* key, bool& field) {
            if (!args.has(key))
                return;
            const bool value = args.boolean(key, field);
            if (value != field) {
                field = value;
                updated << QLatin1String(key);
            }
        };
        const auto setInt = [&](const char* key, int& field) {
            if (!args.has(key))
                return;
            const int value = args.integer(key, field);
            if (value != field) {
                field = value;
                updated << QLatin1String(key);
            }
        };
        const auto setString = [&](const char* key, QString& field) {
            if (!args.has(key))
                return;
            const QString value = args.str(key, field);
            if (value != field) {
                field = value;
                updated << QLatin1String(key);
            }
        };
        setInt("speed_percent", settings.speedPercent);
        setBool("turbo", settings.turbo);
        setBool("plus_ppi", settings.plusPpi);
        setBool("fast_disc", settings.fastDisc);
        setInt("crtc_type", settings.crtcType);
        setInt("monitor_type", settings.monitorType);
        setInt("brightness", settings.brightness);
        setInt("vertical_hold", settings.verticalHold);
        setBool("linear_palette", settings.linearPalette);
        setBool("pal_emulation", settings.palEmulation);
        setBool("crt_shader", settings.crtShader);
        setBool("whole_raster", settings.wholeRaster);
        setBool("display_sync", settings.displaySync);
        setBool("display_every", settings.displayEvery);
        setInt("display_every_frames", settings.displayEveryFrames);
        setBool("sound_on", settings.soundOn);
        setInt("sound_rate", settings.soundRate);
        setBool("sound_16bit", settings.sound16Bit);
        setBool("sound_stereo", settings.soundStereo);
        setInt("sound_volume", settings.soundVolume);
        setInt("noise_volume", settings.noiseVolume);
        setBool("tape_sounds", settings.tapeSounds);
        setBool("disc_sounds", settings.discSounds);
        setBool("keyboard_sounds", settings.keyboardSounds);
        setBool("printer_sounds", settings.printerSounds);
        setBool("am_drum", settings.amDrum);
        setBool("joystick", settings.joystick);
        setBool("amx_mouse", settings.amxMouse);
        setBool("screenshot_on_flyback", settings.screenshotOnFlyback);
        setBool("screenshot_half_size", settings.screenshotHalfSize);
        setBool("screenshot_half_height", settings.screenshotHalfHeight);
        setString("screenshot_folder", settings.screenshotFolder);
        setBool("drive_led", settings.driveLed);
        setBool("show_drive_cylinders", settings.showDriveCylinders);
        setBool("keys_on_screen", settings.keysOnScreen);
        setInt("keys_corner", settings.keysCorner);
        setBool("keys_large", settings.keysLarge);
        setBool("welcome_picture", settings.welcomePicture);
        setBool("debugger_hide_on_run", settings.debuggerHideOnRun);
        setBool("debugger_real_time", settings.debuggerRealTime);
        setBool("assembler_push_pc_on_run", settings.assemblerPushPc);
        setBool("assembler_hide_output", settings.assemblerHideOutput);
        setString("assembler_library_path", settings.assemblerLibraryPath);
        const QString applyError = window_->applySettings(settings, false);
        if (!applyError.isEmpty())
            return errorResult(applyError);
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        QJsonObject o;
        QJsonArray changed;
        for (const QString& key : updated)
            changed.append(key);
        o.insert(QStringLiteral("updated"), changed);
        o.insert(QStringLiteral("settings"), settingsJson(window_->settings_));
        return textResult(o);
    }
    if (name == QLatin1String("profiles_list")) {
        found = true;
        const QString builtIn = Settings::profileFolder();
        const QString user = Settings::userProfileFolder();
        const QStringList kinds = {QStringLiteral("*.tpf"), QStringLiteral("*.wpf")};
        QList<QFileInfo> files = QDir(builtIn).entryInfoList(kinds, QDir::Files);
        if (QDir(user) != QDir(builtIn))
            files += QDir(user).entryInfoList(kinds, QDir::Files);
        std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) {
            const int order = a.completeBaseName().compare(b.completeBaseName(), Qt::CaseInsensitive);
            return order != 0 ? order < 0 : a.absoluteFilePath() < b.absoluteFilePath();
        });
        QJsonArray profiles;
        QSet<QString> seen;
        for (const QFileInfo& file : files) {
            const QString absolute = file.absoluteFilePath();
            if (seen.contains(absolute))
                continue;
            seen.insert(absolute);
            profiles.append(profileJson(file, builtIn, user));
        }
        QJsonObject o;
        o.insert(QStringLiteral("profiles"), profiles);
        o.insert(QStringLiteral("count"), static_cast<int>(profiles.size()));
        o.insert(QStringLiteral("profile_folder"), builtIn);
        o.insert(QStringLiteral("user_profile_folder"), user);
        return textResult(o);
    }
    if (name == QLatin1String("profile_load")) {
        found = true;
        QString path;
        if (args.has("path"))
            path = args.str("path").trimmed();
        if (path.isEmpty() && args.has("name")) {
            const QString wanted = args.str("name").trimmed();
            if (wanted.isEmpty())
                return errorResult(QStringLiteral("Argument 'name' must not be empty"));
            const QStringList kinds = {QStringLiteral("*.tpf"), QStringLiteral("*.wpf")};
            QStringList folders{Settings::profileFolder()};
            if (QDir(Settings::userProfileFolder()) != QDir(Settings::profileFolder()))
                folders << Settings::userProfileFolder();
            for (const QString& folder : folders) {
                for (const QFileInfo& file : QDir(folder).entryInfoList(kinds, QDir::Files)) {
                    if (file.completeBaseName().compare(wanted, Qt::CaseInsensitive) == 0
                        || file.fileName().compare(wanted, Qt::CaseInsensitive) == 0) {
                        path = file.absoluteFilePath();
                        break;
                    }
                }
                if (!path.isEmpty())
                    break;
            }
            if (path.isEmpty())
                return errorResult(QStringLiteral("Profile '%1' not found").arg(wanted));
        }
        if (path.isEmpty())
            return errorResult(QStringLiteral("Give 'path' or 'name'"));
        if (!QFileInfo(path).isFile())
            return errorResult(QStringLiteral("Profile %1 does not exist").arg(QDir::toNativeSeparators(path)));
        Settings profile = window_->settings_;
        if (!profile.loadProfile(path))
            return errorResult(QStringLiteral("Cannot read profile %1").arg(QDir::toNativeSeparators(path)));
        const QString applyError = window_->applySettings(profile, false);
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        if (!applyError.isEmpty())
            return errorResult(applyError);
        QJsonObject o;
        o.insert(QStringLiteral("loaded"), true);
        o.insert(QStringLiteral("path"), QFileInfo(path).absoluteFilePath());
        o.insert(QStringLiteral("machine"), machineJson(window_->settings_.machine));
        o.insert(QStringLiteral("crtc_type"), window_->settings_.crtcType);
        o.insert(QStringLiteral("speed_percent"), window_->settings_.speedPercent);
        return textResult(o);
    }
    if (name == QLatin1String("profile_save")) {
        found = true;
        QString path;
        if (args.has("path"))
            path = args.str("path").trimmed();
        if (path.isEmpty() && args.has("name")) {
            QString name = args.str("name").trimmed();
            if (name.isEmpty())
                return errorResult(QStringLiteral("Argument 'name' must not be empty"));
            if (QFileInfo(name).suffix().isEmpty())
                name += QStringLiteral(".tpf");
            path = QDir(Settings::userProfileFolder()).filePath(name);
        }
        if (path.isEmpty())
            return errorResult(QStringLiteral("Give 'path' or 'name'"));
        if (QFileInfo(path).suffix().isEmpty())
            path += QStringLiteral(".tpf");
        QDir().mkpath(QFileInfo(path).absolutePath());
        unsigned parts = Settings::CrtcPart | Settings::RamPart | Settings::RomsPart;
        QStringList partNames;
        if (args.has("parts")) {
            if (!args.value("parts").isArray())
                return errorResult(QStringLiteral("Argument 'parts' must be an array"));
            parts = 0;
            for (const QJsonValue& value : args.value("parts").toArray()) {
                const QString key = value.toString().trimmed().toLower();
                unsigned bit = 0;
                if (key == QLatin1String("crtc")) bit = Settings::CrtcPart;
                else if (key == QLatin1String("speed")) bit = Settings::SpeedPart;
                else if (key == QLatin1String("fast_disc")) bit = Settings::FastDiscPart;
                else if (key == QLatin1String("ram")) bit = Settings::RamPart;
                else if (key == QLatin1String("roms")) bit = Settings::RomsPart;
                else if (key == QLatin1String("monitor")) bit = Settings::MonitorPart;
                else if (key == QLatin1String("windowed")) bit = Settings::WindowedPart;
                else if (key == QLatin1String("fullscreen")) bit = Settings::FullScreenPart;
                else if (key == QLatin1String("sound")) bit = Settings::SoundPart;
                else if (key == QLatin1String("input")) bit = Settings::InputPart;
                else return errorResult(QStringLiteral("Unknown profile part '%1'").arg(key));
                parts |= bit;
                partNames << key;
            }
            if (parts == 0)
                return errorResult(QStringLiteral("'parts' must name at least one part"));
        } else {
            partNames = {QStringLiteral("crtc"), QStringLiteral("ram"), QStringLiteral("roms")};
        }
        if (!window_->settings_.saveProfile(path, parts))
            return errorResult(QStringLiteral("Cannot write profile %1").arg(QDir::toNativeSeparators(path)));
        QJsonObject o;
        o.insert(QStringLiteral("saved"), true);
        o.insert(QStringLiteral("path"), QFileInfo(path).absoluteFilePath());
        o.insert(QStringLiteral("bytes"), static_cast<int>(QFileInfo(path).size()));
        QJsonArray names;
        for (const QString& part : partNames)
            names.append(part);
        o.insert(QStringLiteral("parts"), names);
        return textResult(o);
    }
    if (name == QLatin1String("plugins_list")) {
        found = true;
        PluginManager* manager = window_->plugins();
        QJsonObject o;
        QJsonArray plugins;
        if (manager) {
            for (const PluginInfo& info : manager->plugins())
                plugins.append(pluginJson(info));
            o.insert(QStringLiteral("folder"), PluginManager::folder());
            o.insert(QStringLiteral("started"), manager->started());
            QJsonArray disabled;
            for (const QString& id : manager->disabled())
                disabled.append(id);
            o.insert(QStringLiteral("disabled"), disabled);
        } else {
            o.insert(QStringLiteral("folder"), PluginManager::folder());
            o.insert(QStringLiteral("started"), false);
            o.insert(QStringLiteral("disabled"), QJsonArray());
        }
        o.insert(QStringLiteral("plugins"), plugins);
        o.insert(QStringLiteral("count"), static_cast<int>(plugins.size()));
        return textResult(o);
    }
    return {};
}
