#include "mcpserver.h"

#include <QBuffer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTimer>

#include "assemblerdialog.h"
#include "emulator.h"
#include "mainwindow.h"
#include "mcputil.h"

#include "core/cpc.h"
#include "core/keyboard.h"
#include "core/screen_text.h"

namespace {

const char kToolsJson[] = R"JSON([
{"name":"macape_status","description":"State of the machine, screen, drives, tape, recordings, debugger and assembler.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"machine_reset","description":"Reset the machine (cold power-on or warm reset).","inputSchema":{"type":"object","properties":{"cold":{"type":"boolean","default":false}},"additionalProperties":false}},
{"name":"machine_pause","description":"Pause the machine.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"machine_run","description":"Resume the machine.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"machine_step","description":"Execute one instruction while paused.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"machine_step_over","description":"Step over a CALL or repeating instruction while paused.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"machine_run_to","description":"Run until the given address while paused.","inputSchema":{"type":"object","properties":{"address":{"type":"string","description":"Address, e.g. 0x8000 or #8000"}},"required":["address"],"additionalProperties":false}},
{"name":"machine_set_speed","description":"Set emulation speed percentage (5 to 1000).","inputSchema":{"type":"object","properties":{"percent":{"type":"integer","minimum":5,"maximum":1000}},"required":["percent"],"additionalProperties":false}},
{"name":"machine_set_turbo","description":"Turn Turbo Mode on or off.","inputSchema":{"type":"object","properties":{"enabled":{"type":"boolean"}},"required":["enabled"],"additionalProperties":false}},
{"name":"machine_multiface_stop","description":"Press the Multiface red button if one is fitted.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"screen_capture","description":"Capture the current screen as PNG (base64 image); optionally save it to a path.","inputSchema":{"type":"object","properties":{"save_path":{"type":"string"},"whole_raster":{"type":"boolean"}},"additionalProperties":false}},
{"name":"screen_text","description":"Read the text shown on the CPC screen.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"input_type","description":"Type text on the CPC keyboard using Auto Type; waits for completion or timeout.","inputSchema":{"type":"object","properties":{"text":{"type":"string"},"timeout_ms":{"type":"integer","minimum":1,"maximum":60000,"default":5000}},"required":["text"],"additionalProperties":false}},
{"name":"input_key","description":"Press, release or tap one CPC key by name (e.g. Enter, Space, A, JoyFire1).","inputSchema":{"type":"object","properties":{"key":{"type":"string"},"action":{"type":"string","enum":["tap","down","up"],"default":"tap"},"frames":{"type":"integer","minimum":1,"maximum":200,"default":4}},"required":["key"],"additionalProperties":false}},
{"name":"input_amx_mouse","description":"Move/click the AMX mouse (buttons: bit0 left, bit1 right, bit2 middle); enabled=false turns AMX mouse mode off.","inputSchema":{"type":"object","properties":{"dx":{"type":"integer"},"dy":{"type":"integer"},"buttons":{"type":"integer","minimum":0,"maximum":7},"enabled":{"type":"boolean","default":true}},"additionalProperties":false}},
{"name":"input_release_all","description":"Release all held CPC keys, including Joy keys.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"disc_list","description":"List the discs in all drives.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"disc_insert","description":"Insert a disc image into a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string","description":"A-D or 0-3"},"path":{"type":"string"}},"required":["drive","path"],"additionalProperties":false}},
{"name":"disc_eject","description":"Remove the disc from a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"}},"required":["drive"],"additionalProperties":false}},
{"name":"disc_save","description":"Write the changed disc in a drive back to its image file.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"}},"required":["drive"],"additionalProperties":false}},
{"name":"disc_new_blank","description":"Create a blank formatted disc image and insert it in a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"path":{"type":"string"},"format":{"type":"string"}},"required":["drive","path"],"additionalProperties":false}},
{"name":"disc_format","description":"Format the disc in a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"format":{"type":"string"},"clear_unused":{"type":"boolean","default":true}},"required":["drive"],"additionalProperties":false}},
{"name":"disc_flip","description":"Flip the disc in a drive with its spare disc.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"}},"required":["drive"],"additionalProperties":false}},
{"name":"disc_swap","description":"Swap the discs in drives A and B.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"disc_files_list","description":"List files in the CP/M directory of the disc in a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"}},"required":["drive"],"additionalProperties":false}},
{"name":"disc_file_read","description":"Read a file from the disc in a drive (base64 data; trailing CP/M 0x1A padding removed unless raw).","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"name":{"type":"string"},"user":{"type":"integer","default":0},"raw":{"type":"boolean","default":false}},"required":["drive","name"],"additionalProperties":false}},
{"name":"disc_file_write","description":"Write a file to the disc in a drive from text, hex, base64 or bytes.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"name":{"type":"string"},"user":{"type":"integer","default":0},"text":{"type":"string"},"hex":{"type":"string"},"base64":{"type":"string"},"bytes":{"type":"array","items":{"type":"integer"}}},"required":["drive","name"],"additionalProperties":false}},
{"name":"disc_file_remove","description":"Delete a file from the disc in a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"name":{"type":"string"},"user":{"type":"integer","default":0}},"required":["drive","name"],"additionalProperties":false}},
{"name":"disc_file_rename","description":"Rename a file on the disc in a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"name":{"type":"string"},"new_name":{"type":"string"},"user":{"type":"integer","default":0}},"required":["drive","name","new_name"],"additionalProperties":false}},
{"name":"disc_file_set_attributes","description":"Set read-only/system attributes of a file on the disc in a drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"},"name":{"type":"string"},"user":{"type":"integer","default":0},"read_only":{"type":"boolean"},"system":{"type":"boolean"}},"required":["drive","name"],"additionalProperties":false}},
{"name":"tape_status","description":"State of the cassette deck.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"tape_insert","description":"Insert a CDT/TZX/WAV/VOC tape image and press Play.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"tape_eject","description":"Remove the tape from the deck.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"tape_control","description":"Control the tape: play, stop, rewind or seek_block.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["play","stop","rewind","seek_block"]},"block":{"type":"integer","minimum":0}},"required":["action"],"additionalProperties":false}},
{"name":"tape_blocks","description":"List the blocks of the tape in the deck.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"tape_record_start","description":"Start recording the CPC writing to tape into a CDT file.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"tape_record_stop","description":"Stop tape recording and write the CDT file.","inputSchema":{"type":"object","properties":{"insert":{"type":"boolean","default":false}},"additionalProperties":false}},
{"name":"snapshot_save","description":"Save a SNA snapshot of the machine to a path.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"snapshot_load","description":"Load a SNA snapshot from a path.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"snapshot_quick_save","description":"Quick-save the machine state (F5).","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"snapshot_quick_load","description":"Quick-load the machine state (F6).","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"session_record_start","description":"Start recording a keyboard/joystick session to a file.","inputSchema":{"type":"object","properties":{"path":{"type":"string"},"from_cold_reset":{"type":"boolean","default":false}},"required":["path"],"additionalProperties":false}},
{"name":"session_record_stop","description":"Stop session recording and write the .snr file.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"session_play","description":"Play back a recorded session from a file.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"session_stop","description":"Stop session playback.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"session_status","description":"State of session recording/playback.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"registers_get","description":"Read the Z80 registers.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"register_set","description":"Set one register while paused (AF, BC, DE, HL, AF', IX, IY, SP, PC, I, R, IM, F, IFF). Value in hex or number.","inputSchema":{"type":"object","properties":{"name":{"type":"string"},"value":{"description":"Number or hex string"}},"required":["name","value"],"additionalProperties":false}},
{"name":"memory_read","description":"Read memory at an address (hex string returned).","inputSchema":{"type":"object","properties":{"address":{"description":"Address"},"length":{"type":"integer","minimum":1,"maximum":65536},"ram":{"type":"boolean","default":false}},"required":["address","length"],"additionalProperties":false}},
{"name":"memory_write","description":"Write bytes to memory from hex, base64, bytes array or text.","inputSchema":{"type":"object","properties":{"address":{"description":"Address"},"hex":{"type":"string"},"base64":{"type":"string"},"bytes":{"type":"array","items":{"type":"integer"}},"text":{"type":"string"}},"required":["address"],"additionalProperties":false}},
{"name":"memory_disassemble","description":"Disassemble instructions from an address.","inputSchema":{"type":"object","properties":{"address":{"description":"Address"},"count":{"type":"integer","minimum":1,"maximum":256,"default":16}},"required":["address"],"additionalProperties":false}},
{"name":"symbols_list","description":"List the program's symbols, optionally filtered by name substring.","inputSchema":{"type":"object","properties":{"filter":{"type":"string"}},"additionalProperties":false}},
{"name":"symbols_load","description":"Load a symbol file into the program's symbols.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"symbols_clear_loaded","description":"Clear symbols loaded from files.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"breakpoint_list","description":"List code breakpoints with conditions and pass counts.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"breakpoint_set","description":"Set or update a code breakpoint at an address.","inputSchema":{"type":"object","properties":{"address":{"description":"Address"},"condition":{"type":"string"},"pass_count":{"type":"integer","minimum":0,"default":0}},"required":["address"],"additionalProperties":false}},
{"name":"breakpoint_clear","description":"Clear one code breakpoint (address) or all when no address is given.","inputSchema":{"type":"object","properties":{"address":{"description":"Address"}},"additionalProperties":false}},
{"name":"breakpoint_memory_list","description":"List memory breakpoints.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"breakpoint_memory_add","description":"Add a memory read or write breakpoint over an address range.","inputSchema":{"type":"object","properties":{"address":{"description":"Start address"},"size":{"type":"integer","minimum":1,"maximum":65536,"default":1},"write":{"type":"boolean","default":false},"condition":{"type":"string"},"pass_count":{"type":"integer","minimum":0,"default":0}},"required":["address"],"additionalProperties":false}},
{"name":"breakpoint_memory_remove","description":"Remove a memory breakpoint by index or address.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0},"address":{"description":"Address"},"write":{"type":"boolean"}},"additionalProperties":false}},
{"name":"breakpoint_io_list","description":"List I/O port breakpoints.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"breakpoint_io_add","description":"Add an I/O port breakpoint.","inputSchema":{"type":"object","properties":{"port":{"description":"Port"},"mask":{"description":"Port mask, default 0xFFFF"},"input":{"type":"boolean","default":true},"output":{"type":"boolean","default":true},"description":{"type":"string"},"filter":{"type":"string"},"condition":{"type":"string"},"pass_count":{"type":"integer","minimum":0,"default":0}},"required":["port"],"additionalProperties":false}},
{"name":"breakpoint_io_remove","description":"Remove an I/O breakpoint by index or port.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0},"port":{"description":"Port"}},"additionalProperties":false}},
{"name":"breakpoints_set_enabled","description":"Enable or disable all breakpoints.","inputSchema":{"type":"object","properties":{"enabled":{"type":"boolean"}},"required":["enabled"],"additionalProperties":false}},
{"name":"debugger_set_break_instructions","description":"Enable or disable pausing on ED FF break instructions.","inputSchema":{"type":"object","properties":{"enabled":{"type":"boolean"}},"required":["enabled"],"additionalProperties":false}},
{"name":"debug_run_until_stopped","description":"Run the machine until a breakpoint/step stops it or the timeout expires.","inputSchema":{"type":"object","properties":{"timeout_ms":{"type":"integer","minimum":1,"maximum":60000,"default":5000}},"additionalProperties":false}},
{"name":"debug_step","description":"Single-step while paused; set over=true to step over calls.","inputSchema":{"type":"object","properties":{"over":{"type":"boolean","default":false}},"additionalProperties":false}},
{"name":"assembler_open","description":"Open an assembler source path in a tab, or create a new tab when path is omitted.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"additionalProperties":false}},
{"name":"assembler_set_text","description":"Replace the text of an assembler tab.","inputSchema":{"type":"object","properties":{"text":{"type":"string"},"index":{"type":"integer","minimum":0}},"required":["text"],"additionalProperties":false}},
{"name":"assembler_get_text","description":"Get the text and info of an assembler tab.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0}},"additionalProperties":false}},
{"name":"assembler_assemble","description":"Assemble a tab (current tab by default) into the machine.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0}},"additionalProperties":false}},
{"name":"assembler_run","description":"Assemble a tab (current tab by default) and run it.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0}},"additionalProperties":false}},
{"name":"assembler_result","description":"Result of the last assembly: errors, symbols, listing, memory and run address.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"assembler_save","description":"Save an assembler tab to its file, or to path when given.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0},"path":{"type":"string"}},"additionalProperties":false}},
{"name":"assembler_close","description":"Close an assembler tab without asking.","inputSchema":{"type":"object","properties":{"index":{"type":"integer","minimum":0}},"additionalProperties":false}},
{"name":"assembler_set_options","description":"Set assembler options: library_path, push_pc_on_run, hide_output.","inputSchema":{"type":"object","properties":{"library_path":{"type":"string"},"push_pc_on_run":{"type":"boolean"},"hide_output":{"type":"boolean"}},"additionalProperties":false}},
{"name":"cartridge_insert","description":"Insert a CPR cartridge (Plus) and restart the machine on it.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"cartridge_eject","description":"Eject the Plus cartridge and return to the machine it was put into.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"machine_configure","description":"Configure the machine model, RAM, ROMs, Multiface and expansion cards (same MachineConfig as Settings).","inputSchema":{"type":"object","properties":{"model":{"type":"string","enum":["cpc464","cpc664","cpc6128","plus464","plus6128"]},"ram":{"type":"string","enum":["64k","128k","256k","4m"]},"silicon_disc":{"type":"boolean"},"lower_rom":{"type":"string"},"upper_roms":{"type":"array","items":{"type":"string"}},"rom32":{"type":"boolean"},"disable_all_roms":{"type":"boolean"},"only_lower0_and7":{"type":"boolean"},"cartridge":{"type":"string"},"cartridge_enabled":{"type":"boolean"},"plus":{"type":"boolean"},"large_cartridges":{"type":"boolean"},"c4cpc":{"type":"boolean"},"c4cpc_card":{"type":"string"},"c4cpc_switches":{"type":"integer","minimum":0,"maximum":15},"multiface_rom":{"type":"string"},"multiface_enabled":{"type":"boolean"},"cards":{"type":"array","items":{"type":"string","enum":["none","xmem","xmass","dandanator"]}},"xmem_switches":{"type":"object","properties":{"ram6128":{"type":"boolean"},"boot_rom":{"type":"boolean"},"rom_free":{"type":"boolean"},"read_rom":{"type":"boolean"}},"additionalProperties":false},"xmem_flash":{"type":"string"},"xmass_disc":{"type":"string"},"dandanator_file":{"type":"string"},"dandanator_boot":{"type":"string","enum":["cartridge","slot31","machine"]}},"required":["model"],"additionalProperties":false}},
{"name":"c4cpc_config","description":"Fit or remove the C4CPC cartridge, its micro SD card folder and slot switches.","inputSchema":{"type":"object","properties":{"fitted":{"type":"boolean"},"card":{"type":"string"},"switches":{"type":"integer","minimum":0,"maximum":15}},"required":["fitted"],"additionalProperties":false}},
{"name":"dandanator_config","description":"Configure the Dandanator cartridge file, boot button and expansion port place.","inputSchema":{"type":"object","properties":{"file":{"type":"string"},"boot":{"type":"string","enum":["cartridge","slot31","machine"]},"place":{"type":"integer","minimum":0,"maximum":3}},"additionalProperties":false}},
{"name":"xmem_write_roms","description":"Write one or more 16K ROMs to X-MEM flash places (0-31) in the card and/or flash file.","inputSchema":{"type":"object","properties":{"roms":{"type":"array","items":{"type":"object","properties":{"place":{"type":"integer","minimum":0,"maximum":31},"hex":{"type":"string"},"base64":{"type":"string"},"text":{"type":"string"},"bytes":{"type":"array","items":{"type":"integer"}}},"required":["place"],"additionalProperties":false}},"file":{"type":"string"}},"required":["roms"],"additionalProperties":false}},
{"name":"xmem_flash_info","description":"Report the X-MEM flash file, switches and the ROMs present in its 32 places.","inputSchema":{"type":"object","properties":{"file":{"type":"string"}},"additionalProperties":false}},
{"name":"gotek_status","description":"State of the Gotek drive: drive, USB key, display, image and slot.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"gotek_set_drive","description":"Put a Gotek in place of drive A-D, or 'none' to restore the 3 inch drive.","inputSchema":{"type":"object","properties":{"drive":{"type":"string"}},"required":["drive"],"additionalProperties":false}},
{"name":"gotek_set_key","description":"Set the folder that is the Gotek's USB key; empty removes it.","inputSchema":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false}},
{"name":"gotek_press","description":"Press a Gotek button (left, right or both).","inputSchema":{"type":"object","properties":{"buttons":{"type":"string","enum":["left","right","both"]}},"required":["buttons"],"additionalProperties":false}},
{"name":"graphics_view","description":"View a memory region as tiles in the Graphics Finder; returns PNG image and metadata.","inputSchema":{"type":"object","properties":{"mode":{"type":"integer","minimum":-1,"maximum":3},"zoom":{"type":"integer","minimum":1,"maximum":16},"address":{"description":"Address, e.g. 0xC000 or #C000"},"width":{"type":"integer","minimum":1,"maximum":80},"height":{"type":"integer","minimum":1,"maximum":200},"encoding":{"type":"string","enum":["cpc","screen","linear","reverse"]}},"additionalProperties":false}},
{"name":"graphics_set_view","description":"Change the Graphics Finder view (mode, zoom, address, tile width/height, encoding).","inputSchema":{"type":"object","properties":{"mode":{"type":"integer","minimum":-1,"maximum":3},"zoom":{"type":"integer","minimum":1,"maximum":16},"address":{"description":"Address, e.g. 0xC000 or #C000"},"width":{"type":"integer","minimum":1,"maximum":80},"height":{"type":"integer","minimum":1,"maximum":200},"encoding":{"type":"string","enum":["cpc","screen","linear","reverse"]}},"additionalProperties":false}},
{"name":"graphics_select","description":"Select a run of tiles in the Graphics Finder; omit start to clear the selection.","inputSchema":{"type":"object","properties":{"start":{"type":"integer","minimum":0},"count":{"type":"integer","minimum":1,"maximum":65536}},"additionalProperties":false}},
{"name":"graphics_selection","description":"Return the selected tiles as PNG, assembler text and bytes.","inputSchema":{"type":"object","properties":{"merged":{"type":"boolean","default":false}},"additionalProperties":false}},
{"name":"graphics_mark_as_data","description":"Mark the selected tiles as data for the debugger's disassembly.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"graphics_mark_data_clear","description":"Clear marked data areas; give address and length to clear only an overlapping range.","inputSchema":{"type":"object","properties":{"address":{"description":"Address, e.g. 0xC000"},"length":{"type":"integer","minimum":1,"maximum":65536}},"additionalProperties":false}},
{"name":"library_search","description":"Search, filter and sort the Library's programs without opening its window.","inputSchema":{"type":"object","properties":{"query":{"type":"string"},"kinds":{"type":"array","items":{"type":"string","enum":["disc","snapshot","tape","cartridge","session"]}},"machine":{"type":"string","enum":["any","cpc","plus"],"default":"any"},"category":{"type":"string"},"subcategory":{"type":"string"},"sort":{"type":"string","enum":["title","year","subcategory","kind","release","origin","dump","ai","side"],"default":"title"},"descending":{"type":"boolean","default":false},"limit":{"type":"integer","minimum":1,"maximum":1000,"default":200}},"additionalProperties":false}},
{"name":"library_categories","description":"List the Library categories and program counts.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"library_insert","description":"Insert a Library program into the machine or a drive, by title or path.","inputSchema":{"type":"object","properties":{"title":{"type":"string"},"path":{"type":"string"},"member":{"type":"string"},"drive":{"type":"string","default":"A"},"kind":{"type":"string","enum":["disc","snapshot","tape","cartridge","session"]}},"additionalProperties":false}},
{"name":"library_set_folders","description":"Set the folders the Library scans.","inputSchema":{"type":"object","properties":{"folders":{"type":"array","items":{"type":"string"}}},"required":["folders"],"additionalProperties":false}},
{"name":"recording_start","description":"Start recording a WAV, YM or AVI file to a path.","inputSchema":{"type":"object","properties":{"kind":{"type":"string","enum":["wav","ym","avi"]},"path":{"type":"string"}},"required":["kind","path"],"additionalProperties":false}},
{"name":"recording_stop","description":"Stop one recording kind, or all active recordings when kind is omitted.","inputSchema":{"type":"object","properties":{"kind":{"type":"string","enum":["wav","ym","avi"]}},"additionalProperties":false}},
{"name":"screenshot_save","description":"Save a screenshot to a path (PNG by default), with optional half size/height and flyback frame choice.","inputSchema":{"type":"object","properties":{"path":{"type":"string"},"half_size":{"type":"boolean"},"half_height":{"type":"boolean"},"on_flyback":{"type":"boolean"}},"required":["path"],"additionalProperties":false}},
{"name":"thumbnail_save","description":"Make the current screen the Library thumbnail of the program in the machine, or add it to its snapshots.","inputSchema":{"type":"object","properties":{"mode":{"type":"string","enum":["replace","add"],"default":"replace"}},"additionalProperties":false}},
{"name":"printer_get_output","description":"Read the text captured from the printer port in assembler (mode 4) without clearing it.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"printer_clear_output","description":"Clear the text captured from the printer port.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"printer_set_mode","description":"Set the printer port mode: disabled, digiblaster, dmp2000, file or assembler.","inputSchema":{"type":"object","properties":{"mode":{"type":"string","enum":["disabled","digiblaster","dmp2000","file","assembler"]},"file":{"type":"string"}},"required":["mode"],"additionalProperties":false}},
{"name":"dmp2000_status","description":"State of the DMP2000: presence, lamps, paper, switches, impression, sheets and printed text.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"dmp2000_paper","description":"Set the DMP2000 paper, thickness lever and DIP switch banks.","inputSchema":{"type":"object","properties":{"paper":{"type":"string","enum":["a4","fanfold11","fanfold12"]},"lever":{"type":"integer","minimum":1,"maximum":5},"ds1":{"type":"integer","minimum":0,"maximum":255},"ds2":{"type":"integer","minimum":0,"maximum":1023}},"additionalProperties":false}},
{"name":"printer_export_pdf","description":"Export the sheets printed by the DMP2000 to a PDF file.","inputSchema":{"type":"object","properties":{"path":{"type":"string"},"dots_per_inch":{"type":"integer","minimum":72,"maximum":1200,"default":600}},"required":["path"],"additionalProperties":false}},
{"name":"dmp2000_button","description":"Press a DMP2000 button: online toggle/set, line_feed, form_feed or load_paper.","inputSchema":{"type":"object","properties":{"button":{"type":"string","enum":["online","line_feed","form_feed","load_paper"]},"online":{"type":"boolean"}},"required":["button"],"additionalProperties":false}},
{"name":"settings_get","description":"Read the current settings (safe, structured view).","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"settings_update","description":"Update safe settings keys (display, speed, sound, input, screenshots, assembler, debugger).","inputSchema":{"type":"object","properties":{"speed_percent":{"type":"integer","minimum":5,"maximum":1000},"turbo":{"type":"boolean"},"plus_ppi":{"type":"boolean"},"fast_disc":{"type":"boolean"},"crtc_type":{"type":"integer","minimum":0,"maximum":4},"monitor_type":{"type":"integer","minimum":0,"maximum":2},"brightness":{"type":"integer","minimum":-100,"maximum":100},"vertical_hold":{"type":"integer","minimum":-32,"maximum":32},"linear_palette":{"type":"boolean"},"pal_emulation":{"type":"boolean"},"crt_shader":{"type":"boolean"},"whole_raster":{"type":"boolean"},"display_sync":{"type":"boolean"},"display_every":{"type":"boolean"},"display_every_frames":{"type":"integer","minimum":1,"maximum":50},"sound_on":{"type":"boolean"},"sound_rate":{"type":"integer","enum":[22050,44100]},"sound_16bit":{"type":"boolean"},"sound_stereo":{"type":"boolean"},"sound_volume":{"type":"integer","minimum":0,"maximum":15},"noise_volume":{"type":"integer","minimum":0,"maximum":15},"tape_sounds":{"type":"boolean"},"disc_sounds":{"type":"boolean"},"keyboard_sounds":{"type":"boolean"},"printer_sounds":{"type":"boolean"},"am_drum":{"type":"boolean"},"joystick":{"type":"boolean"},"amx_mouse":{"type":"boolean"},"screenshot_on_flyback":{"type":"boolean"},"screenshot_half_size":{"type":"boolean"},"screenshot_half_height":{"type":"boolean"},"screenshot_folder":{"type":"string"},"drive_led":{"type":"boolean"},"show_drive_cylinders":{"type":"boolean"},"keys_on_screen":{"type":"boolean"},"keys_corner":{"type":"integer","minimum":0,"maximum":3},"keys_large":{"type":"boolean"},"welcome_picture":{"type":"boolean"},"debugger_hide_on_run":{"type":"boolean"},"debugger_real_time":{"type":"boolean"},"assembler_push_pc_on_run":{"type":"boolean"},"assembler_hide_output":{"type":"boolean"},"assembler_library_path":{"type":"string"}},"additionalProperties":false}},
{"name":"profiles_list","description":"List the built-in and user TuxAPE/WinAPE profiles.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"profile_load","description":"Load a profile by path or name and apply it, keeping MCP enabled.","inputSchema":{"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string"}},"additionalProperties":false}},
{"name":"profile_save","description":"Save the current settings as a profile by path or name; parts selects what to include.","inputSchema":{"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string"},"parts":{"type":"array","items":{"type":"string","enum":["crtc","speed","fast_disc","ram","roms","monitor","windowed","fullscreen","sound","input"]}}},"additionalProperties":false}},
{"name":"crtc_registers","description":"Read the CRTC type, registers and counters.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"asic_registers","description":"Read the Plus ASIC unlock state, palette, sprites, raster and sound channels.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"fdc_status","description":"Read the floppy controller status, phase, command/result bytes, unit/drive state.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"fdc_log","description":"Read the floppy controller's recent command log.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"timers_list","description":"List the debugger condition timers and their statistics.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"timers_clear","description":"Clear all debugger condition timers.","inputSchema":{"type":"object","properties":{},"additionalProperties":false}},
{"name":"memory_search","description":"Search memory for a byte pattern, optionally in RAM only, with start/length and match limit.","inputSchema":{"type":"object","properties":{"text":{"type":"string"},"hex":{"type":"string"},"base64":{"type":"string"},"bytes":{"type":"array","items":{"type":"integer"}},"address":{"description":"Start address, default 0"},"length":{"type":"integer","minimum":1,"maximum":65536,"default":65536},"ram":{"type":"boolean","default":false},"limit":{"type":"integer","minimum":1,"maximum":1000,"default":100}},"additionalProperties":false}},
{"name":"memory_compare","description":"Compare two memory ranges and report their differing bytes.","inputSchema":{"type":"object","properties":{"address_a":{"description":"First address"},"address_b":{"description":"Second address"},"length":{"type":"integer","minimum":1,"maximum":65536},"ram":{"type":"boolean","default":false},"limit":{"type":"integer","minimum":1,"maximum":1000,"default":100}},"required":["address_a","address_b","length"],"additionalProperties":false}},
{"name":"memory_mark_data","description":"Mark an address range as data for the debugger's disassembly.","inputSchema":{"type":"object","properties":{"address":{"description":"Address, e.g. 0x8000"},"length":{"type":"integer","minimum":1,"maximum":65536},"words":{"type":"boolean","default":false}},"required":["address","length"],"additionalProperties":false}},
{"name":"plugins_list","description":"List installed plugins and their status (read-only).","inputSchema":{"type":"object","properties":{},"additionalProperties":false}}
])JSON";

QJsonArray toolCatalog()
{
    static QJsonArray cached;
    if (!cached.isEmpty())
        return cached;
    QJsonParseError parse;
    const QByteArray bytes = QByteArray::fromRawData(kToolsJson, sizeof(kToolsJson) - 1);
    QJsonDocument document = QJsonDocument::fromJson(bytes, &parse);
    QJsonArray tools = document.array();
    static const QSet<QString> readOnly = {
        QStringLiteral("macape_status"), QStringLiteral("screen_capture"), QStringLiteral("screen_text"),
        QStringLiteral("disc_list"), QStringLiteral("disc_files_list"), QStringLiteral("disc_file_read"),
        QStringLiteral("tape_status"), QStringLiteral("tape_blocks"), QStringLiteral("session_status"),
        QStringLiteral("registers_get"), QStringLiteral("memory_read"), QStringLiteral("memory_disassemble"),
        QStringLiteral("symbols_list"), QStringLiteral("breakpoint_list"), QStringLiteral("breakpoint_memory_list"),
        QStringLiteral("breakpoint_io_list"), QStringLiteral("assembler_get_text"), QStringLiteral("assembler_result"),
        QStringLiteral("xmem_flash_info"), QStringLiteral("gotek_status"), QStringLiteral("graphics_view"),
        QStringLiteral("graphics_set_view"), QStringLiteral("graphics_select"), QStringLiteral("graphics_selection"),
        QStringLiteral("library_search"), QStringLiteral("library_categories"), QStringLiteral("printer_get_output"),
        QStringLiteral("dmp2000_status"), QStringLiteral("settings_get"), QStringLiteral("profiles_list"),
        QStringLiteral("crtc_registers"), QStringLiteral("asic_registers"), QStringLiteral("fdc_status"),
        QStringLiteral("fdc_log"), QStringLiteral("timers_list"), QStringLiteral("memory_search"),
        QStringLiteral("memory_compare"), QStringLiteral("plugins_list"),
    };
    static const QSet<QString> destructive = {
        QStringLiteral("machine_reset"), QStringLiteral("disc_insert"), QStringLiteral("disc_eject"),
        QStringLiteral("disc_new_blank"), QStringLiteral("disc_format"), QStringLiteral("disc_file_write"),
        QStringLiteral("disc_file_remove"), QStringLiteral("disc_file_rename"),
        QStringLiteral("disc_file_set_attributes"), QStringLiteral("tape_insert"), QStringLiteral("tape_eject"),
        QStringLiteral("snapshot_load"), QStringLiteral("snapshot_quick_load"), QStringLiteral("session_play"),
        QStringLiteral("assembler_close"), QStringLiteral("cartridge_insert"), QStringLiteral("cartridge_eject"),
        QStringLiteral("machine_configure"), QStringLiteral("c4cpc_config"), QStringLiteral("dandanator_config"),
        QStringLiteral("xmem_write_roms"), QStringLiteral("gotek_set_drive"), QStringLiteral("gotek_set_key"),
        QStringLiteral("gotek_press"), QStringLiteral("graphics_mark_as_data"), QStringLiteral("graphics_mark_data_clear"),
        QStringLiteral("library_insert"), QStringLiteral("library_set_folders"), QStringLiteral("thumbnail_save"),
        QStringLiteral("printer_clear_output"), QStringLiteral("printer_set_mode"), QStringLiteral("dmp2000_paper"),
        QStringLiteral("dmp2000_button"), QStringLiteral("profile_load"), QStringLiteral("settings_update"),
        QStringLiteral("memory_mark_data"), QStringLiteral("timers_clear"),
    };
    for (int i = 0; i < tools.size(); ++i) {
        QJsonObject tool = tools[i].toObject();
        const QString name = tool.value(QStringLiteral("name")).toString();
        QJsonObject notes;
        notes.insert(QStringLiteral("readOnlyHint"), readOnly.contains(name));
        notes.insert(QStringLiteral("destructiveHint"), destructive.contains(name));
        notes.insert(QStringLiteral("idempotentHint"), readOnly.contains(name));
        tool.insert(QStringLiteral("annotations"), notes);
        tools[i] = tool;
    }
    cached = tools;
    return cached;
}

std::optional<tuxape::CpcKey> cpcKeyByName(const QString& raw)
{
    struct Entry {
        const char* name;
        tuxape::CpcKey key;
    };
    static const Entry entries[] = {
        {"CursorUp", tuxape::CpcKey::CursorUp}, {"CursorRight", tuxape::CpcKey::CursorRight},
        {"CursorDown", tuxape::CpcKey::CursorDown}, {"F9", tuxape::CpcKey::F9},
        {"F6", tuxape::CpcKey::F6}, {"F3", tuxape::CpcKey::F3}, {"Enter", tuxape::CpcKey::Enter},
        {"FDot", tuxape::CpcKey::FDot}, {"CursorLeft", tuxape::CpcKey::CursorLeft},
        {"Copy", tuxape::CpcKey::Copy}, {"F7", tuxape::CpcKey::F7}, {"F8", tuxape::CpcKey::F8},
        {"F5", tuxape::CpcKey::F5}, {"F1", tuxape::CpcKey::F1}, {"F2", tuxape::CpcKey::F2},
        {"F0", tuxape::CpcKey::F0}, {"Clr", tuxape::CpcKey::Clr}, {"LeftBracket", tuxape::CpcKey::LeftBracket},
        {"Return", tuxape::CpcKey::Return}, {"RightBracket", tuxape::CpcKey::RightBracket},
        {"F4", tuxape::CpcKey::F4}, {"Shift", tuxape::CpcKey::Shift}, {"Backslash", tuxape::CpcKey::Backslash},
        {"Control", tuxape::CpcKey::Control}, {"Caret", tuxape::CpcKey::Caret}, {"Minus", tuxape::CpcKey::Minus},
        {"At", tuxape::CpcKey::At}, {"P", tuxape::CpcKey::P}, {"Semicolon", tuxape::CpcKey::Semicolon},
        {"Colon", tuxape::CpcKey::Colon}, {"Slash", tuxape::CpcKey::Slash}, {"Period", tuxape::CpcKey::Period},
        {"Num0", tuxape::CpcKey::Num0}, {"Num9", tuxape::CpcKey::Num9}, {"O", tuxape::CpcKey::O},
        {"I", tuxape::CpcKey::I}, {"L", tuxape::CpcKey::L}, {"K", tuxape::CpcKey::K},
        {"M", tuxape::CpcKey::M}, {"Comma", tuxape::CpcKey::Comma}, {"Num8", tuxape::CpcKey::Num8},
        {"Num7", tuxape::CpcKey::Num7}, {"U", tuxape::CpcKey::U}, {"Y", tuxape::CpcKey::Y},
        {"H", tuxape::CpcKey::H}, {"J", tuxape::CpcKey::J}, {"N", tuxape::CpcKey::N},
        {"Space", tuxape::CpcKey::Space}, {"Num6", tuxape::CpcKey::Num6}, {"Num5", tuxape::CpcKey::Num5},
        {"R", tuxape::CpcKey::R}, {"T", tuxape::CpcKey::T}, {"G", tuxape::CpcKey::G},
        {"F", tuxape::CpcKey::F}, {"B", tuxape::CpcKey::B}, {"V", tuxape::CpcKey::V},
        {"Num4", tuxape::CpcKey::Num4}, {"Num3", tuxape::CpcKey::Num3}, {"E", tuxape::CpcKey::E},
        {"W", tuxape::CpcKey::W}, {"S", tuxape::CpcKey::S}, {"D", tuxape::CpcKey::D},
        {"C", tuxape::CpcKey::C}, {"X", tuxape::CpcKey::X}, {"Num1", tuxape::CpcKey::Num1},
        {"Num2", tuxape::CpcKey::Num2}, {"Escape", tuxape::CpcKey::Escape}, {"Q", tuxape::CpcKey::Q},
        {"Tab", tuxape::CpcKey::Tab}, {"A", tuxape::CpcKey::A}, {"CapsLock", tuxape::CpcKey::CapsLock},
        {"Z", tuxape::CpcKey::Z}, {"JoyUp", tuxape::CpcKey::JoyUp}, {"JoyDown", tuxape::CpcKey::JoyDown},
        {"JoyLeft", tuxape::CpcKey::JoyLeft}, {"JoyRight", tuxape::CpcKey::JoyRight},
        {"JoyFire2", tuxape::CpcKey::JoyFire2}, {"JoyFire1", tuxape::CpcKey::JoyFire1},
        {"JoyFire3", tuxape::CpcKey::JoyFire3}, {"Del", tuxape::CpcKey::Del},
    };
    QString normalized = raw.trimmed().toLower();
    normalized.remove(QLatin1Char(' '));
    normalized.remove(QLatin1Char('_'));
    normalized.remove(QLatin1Char('-'));
    if (normalized == QLatin1String("esc"))
        return tuxape::CpcKey::Escape;
    if (normalized == QLatin1String("del") || normalized == QLatin1String("delete"))
        return tuxape::CpcKey::Del;
    if (normalized == QLatin1String("return") || normalized == QLatin1String("enter"))
        return tuxape::CpcKey::Enter;
    if (normalized == QLatin1String("ctrl"))
        return tuxape::CpcKey::Control;
    if (normalized == QLatin1String("space"))
        return tuxape::CpcKey::Space;
    for (const Entry& entry : entries) {
        QString candidate = QString::fromLatin1(entry.name).toLower();
        candidate.remove(QLatin1Char(' '));
        candidate.remove(QLatin1Char('_'));
        candidate.remove(QLatin1Char('-'));
        if (candidate == normalized)
            return entry.key;
    }
    return std::nullopt;
}

}  // namespace

QJsonArray McpServer::toolsList() const
{
    return toolCatalog();
}

QJsonObject McpServer::handleToolCall(const QString& name, const QJsonObject& args, bool& found)
{
    QJsonObject result = runCoreTool(name, args, found);
    if (found)
        return result;
    result = runMediaTool(name, args, found);
    if (found)
        return result;
    result = runDebugTool(name, args, found);
    if (found)
        return result;
    result = runAssemblerTool(name, args, found);
    if (found)
        return result;
    result = runHwTool(name, args, found);
    if (found)
        return result;
    return runExtraTool(name, args, found);
}

QJsonObject McpServer::runCoreTool(const QString& name, const QJsonObject& raw, bool& found)
{
    using namespace mcputil;
    Args args{raw};
    Emulator* emulator = window_->emulator_;
    DiscManager* discs = window_->discs_;

    const auto status = [&] {
        QJsonObject o;
        o.insert(QStringLiteral("model"), modelName(emulator->model()));
        o.insert(QStringLiteral("paused"), emulator->isPaused());
        o.insert(QStringLiteral("speed_percent"), emulator->speedPercent());
        o.insert(QStringLiteral("display_every"), emulator->displayEvery());
        o.insert(QStringLiteral("amx_mouse"), emulator->amxMouse());
        o.insert(QStringLiteral("joystick_enabled"), emulator->joystickEnabled());
        o.insert(QStringLiteral("fast_disc"), emulator->fastDisc());
        o.insert(QStringLiteral("crtc_type"), static_cast<int>(emulator->crtcType()));
        o.insert(QStringLiteral("multiface"), emulator->hasMultiface());
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            auto& z80 = cpc.cpu();
            o.insert(QStringLiteral("turbo"), cpc.turbo());
            o.insert(QStringLiteral("plus_ppi"), cpc.plusPpi());
            o.insert(QStringLiteral("pc"), static_cast<int>(z80.pc));
            o.insert(QStringLiteral("sp"), static_cast<int>(z80.sp));
            o.insert(QStringLiteral("iff"), z80.iff1);
            o.insert(QStringLiteral("im"), static_cast<int>(z80.im));
            o.insert(QStringLiteral("ram_kb"), cpc.memory().ramSizeKb());
            o.insert(QStringLiteral("mode"), static_cast<int>(cpc.gateArray().mode()));
        });
        QJsonArray drives;
        for (int d = 0; d < discs->drives(); ++d)
            drives.append(driveJson(*discs, d));
        o.insert(QStringLiteral("drives"), drives);
        QJsonObject tape;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            const tuxape::TapeDeck& deck = cpc.tape();
            tape.insert(QStringLiteral("loaded"), deck.loaded());
            tape.insert(QStringLiteral("playing"), deck.playing());
            tape.insert(QStringLiteral("recording"), deck.recording());
            tape.insert(QStringLiteral("motor"), deck.motor());
            tape.insert(QStringLiteral("block"), static_cast<int>(deck.block()));
            tape.insert(QStringLiteral("block_count"), static_cast<int>(deck.loaded() ? deck.tape().blocks().size() : 0));
        });
        tape.insert(QStringLiteral("path"), window_->tapePath_);
        tape.insert(QStringLiteral("recording_path"), window_->tapeRecording_);
        o.insert(QStringLiteral("tape"), tape);
        QJsonObject recordings;
        recordings.insert(QStringLiteral("session_recording"), emulator->recordingSession());
        recordings.insert(QStringLiteral("session_playing"), emulator->playingSession());
        recordings.insert(QStringLiteral("wav"), emulator->recordingWav());
        recordings.insert(QStringLiteral("ym"), emulator->recordingYm());
        recordings.insert(QStringLiteral("avi"), emulator->recordingAvi());
        o.insert(QStringLiteral("recordings"), recordings);
        QJsonObject debug;
        debug.insert(QStringLiteral("breakpoints"), static_cast<int>(emulator->breakpoints().size()));
        debug.insert(QStringLiteral("breakpoints_enabled"), emulator->breakpointsEnabled());
        debug.insert(QStringLiteral("break_instructions"), emulator->breakInstructions());
        debug.insert(QStringLiteral("symbols"), static_cast<int>(emulator->symbols().size()));
        o.insert(QStringLiteral("debugger"), debug);
        QJsonObject assembler;
        if (window_->assembler_) {
            assembler.insert(QStringLiteral("open"), true);
            assembler.insert(QStringLiteral("tabs"), window_->assembler_->fileCount());
            assembler.insert(QStringLiteral("current"), window_->assembler_->currentFile());
            assembler.insert(QStringLiteral("file"), window_->assembler_->filePath(window_->assembler_->currentFile()));
        } else {
            assembler.insert(QStringLiteral("open"), false);
        }
        o.insert(QStringLiteral("assembler"), assembler);
        o.insert(QStringLiteral("mcp_socket"), socketPath());
        return o;
    };

    if (name == QLatin1String("macape_status")) {
        found = true;
        return textResult(status());
    }
    if (name == QLatin1String("machine_reset")) {
        found = true;
        const bool cold = args.boolean("cold", false);
        emulator->reset(cold);
        return textResult(status());
    }
    if (name == QLatin1String("machine_pause")) {
        found = true;
        window_->setPaused(true);
        return textResult(status());
    }
    if (name == QLatin1String("machine_run")) {
        found = true;
        window_->setPaused(false);
        return textResult(status());
    }
    if (name == QLatin1String("machine_step")) {
        found = true;
        if (!emulator->isPaused())
            return errorResult(QStringLiteral("The machine must be paused before stepping"));
        emulator->stepInto();
        window_->updateDebugActions();
        return textResult(status());
    }
    if (name == QLatin1String("machine_step_over")) {
        found = true;
        if (!emulator->isPaused())
            return errorResult(QStringLiteral("The machine must be paused before stepping over"));
        emulator->stepOver();
        window_->updateDebugActions();
        return textResult(status());
    }
    if (name == QLatin1String("machine_run_to")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        if (!emulator->isPaused())
            return errorResult(QStringLiteral("The machine must be paused before running to an address"));
        emulator->runTo(static_cast<uint16_t>(address));
        window_->updateDebugActions();
        QJsonObject o = status();
        o.insert(QStringLiteral("run_to"), static_cast<int>(address));
        return textResult(o);
    }
    if (name == QLatin1String("machine_set_speed")) {
        found = true;
        const int percent = args.integer("percent", emulator->speedPercent());
        emulator->setSpeedPercent(percent);
        return textResult(status());
    }
    if (name == QLatin1String("machine_set_turbo")) {
        found = true;
        QString error;
        bool enabled = false;
        if (!requireBool(args, "enabled", enabled, error))
            return errorResult(error);
        emulator->setTurbo(enabled);
        return textResult(status());
    }
    if (name == QLatin1String("machine_multiface_stop")) {
        found = true;
        if (!emulator->hasMultiface())
            return errorResult(QStringLiteral("The Multiface is not fitted"));
        emulator->multifaceStop();
        return textResult(status());
    }
    if (name == QLatin1String("screen_capture")) {
        found = true;
        const bool currentWhole = emulator->withMachine([](tuxape::Cpc& cpc) { return cpc.monitor().fullRaster(); });
        const bool wantedWhole = args.has("whole_raster") ? args.boolean("whole_raster", currentWhole) : currentWhole;
        if (wantedWhole != currentWhole)
            emulator->setWholeRaster(wantedWhole);
        const QImage image = emulator->frame();
        if (wantedWhole != currentWhole)
            emulator->setWholeRaster(currentWhole);
        if (image.isNull())
            return errorResult(QStringLiteral("No frame has been produced yet"));
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer, "PNG"))
            return errorResult(QStringLiteral("Cannot encode the screen as PNG"));
        QJsonObject meta;
        meta.insert(QStringLiteral("width"), image.width());
        meta.insert(QStringLiteral("height"), image.height());
        meta.insert(QStringLiteral("whole_raster"), wantedWhole);
        meta.insert(QStringLiteral("mime"), QStringLiteral("image/png"));
        if (args.has("save_path")) {
            const QString path = args.str("save_path");
            if (path.isEmpty())
                return errorResult(QStringLiteral("Argument 'save_path' must not be empty"));
            if (!image.save(path, "PNG"))
                return errorResult(QStringLiteral("Cannot write %1").arg(path));
            meta.insert(QStringLiteral("saved"), path);
        }
        QJsonObject text;
        text.insert(QStringLiteral("type"), QStringLiteral("text"));
        text.insert(QStringLiteral("text"), QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact)));
        QJsonObject pic;
        pic.insert(QStringLiteral("type"), QStringLiteral("image"));
        pic.insert(QStringLiteral("mimeType"), QStringLiteral("image/png"));
        pic.insert(QStringLiteral("data"), QString::fromLatin1(png.toBase64()));
        QJsonArray content;
        content.append(text);
        content.append(pic);
        QJsonObject result;
        result.insert(QStringLiteral("content"), content);
        result.insert(QStringLiteral("isError"), false);
        return result;
    }
    if (name == QLatin1String("screen_text")) {
        found = true;
        const QString text = QString::fromStdString(
            emulator->withMachine([](tuxape::Cpc& cpc) { return tuxape::readScreenText(cpc); }));
        QJsonObject o;
        o.insert(QStringLiteral("text"), text);
        o.insert(QStringLiteral("lines"), text.split(QLatin1Char('\n')).size());
        return textResult(o);
    }
    if (name == QLatin1String("input_type")) {
        found = true;
        QString error;
        const QString text = args.requireString("text", error);
        if (!error.isEmpty())
            return errorResult(error);
        const int timeout = std::clamp(args.integer("timeout_ms", 5000), 1, 60000);
        emulator->autoType(text);
        const bool done = waitFor([&] { return !emulator->autoTyping(); }, timeout);
        QJsonObject o;
        o.insert(QStringLiteral("completed"), done);
        o.insert(QStringLiteral("still_typing"), emulator->autoTyping());
        o.insert(QStringLiteral("timeout_ms"), timeout);
        return textResult(o);
    }
    if (name == QLatin1String("input_key")) {
        found = true;
        QString error;
        const QString keyName = args.requireString("key", error);
        if (!error.isEmpty())
            return errorResult(error);
        const auto key = cpcKeyByName(keyName);
        if (!key)
            return errorResult(QStringLiteral("Unknown CPC key '%1'").arg(keyName));
        const QString action = args.str("action", QStringLiteral("tap")).toLower();
        if (action != QLatin1String("tap") && action != QLatin1String("down") && action != QLatin1String("up"))
            return errorResult(QStringLiteral("Action must be tap, down or up"));
        const int frames = std::clamp(args.integer("frames", 4), 1, 200);
        const tuxape::CpcKey cpcKey = *key;
        const auto set = [&](bool down) {
            emulator->withMachine([&](tuxape::Cpc& cpc) { cpc.keyboard().set(cpcKey, down); });
        };
        const int keyId = static_cast<int>(cpcKey);
        if (action == QLatin1String("down")) {
            ++tapGenerations_[keyId];
            set(true);
        } else if (action == QLatin1String("up")) {
            ++tapGenerations_[keyId];
            set(false);
        } else {
            const quint64 generation = ++tapGenerations_[keyId];
            set(true);
            QTimer::singleShot(frames * 20, this, [this, cpcKey, keyId, generation] {
                if (tapGenerations_.value(keyId) != generation)
                    return;
                if (window_ && window_->emulator_)
                    window_->emulator_->withMachine([&](tuxape::Cpc& cpc) { cpc.keyboard().set(cpcKey, false); });
            });
        }
        QJsonObject o;
        o.insert(QStringLiteral("key"), keyName);
        o.insert(QStringLiteral("action"), action);
        o.insert(QStringLiteral("frames"), frames);
        return textResult(o);
    }
    if (name == QLatin1String("input_amx_mouse")) {
        found = true;
        if (args.has("enabled") && !args.value("enabled").isBool())
            return errorResult(QStringLiteral("Argument 'enabled' must be a boolean"));
        const bool enable = args.boolean("enabled", true);
        if (!enable) {
            emulator->setAmxMouse(false);
            QJsonObject o;
            o.insert(QStringLiteral("enabled"), false);
            return textResult(o);
        }
        if (!emulator->amxMouse())
            emulator->setAmxMouse(true);
        const int dx = args.integer("dx", 0);
        const int dy = args.integer("dy", 0);
        if (dx || dy)
            emulator->amxMouseMoved(dx, dy);
        if (args.has("buttons")) {
            const int buttons = std::clamp(args.integer("buttons", 0), 0, 7);
            emulator->amxMouseButtons(static_cast<unsigned>(buttons));
        }
        QJsonObject o;
        o.insert(QStringLiteral("enabled"), true);
        o.insert(QStringLiteral("dx"), dx);
        o.insert(QStringLiteral("dy"), dy);
        return textResult(o);
    }
    if (name == QLatin1String("input_release_all")) {
        found = true;
        emulator->releaseAllKeys();
        QJsonObject o;
        o.insert(QStringLiteral("released"), true);
        return textResult(o);
    }
    return {};
}
