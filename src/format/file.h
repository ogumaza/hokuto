// SPDX-License-Identifier: MIT

// Hokuto's files (.hok) in memory, and their binary form. A file is a sound archive in Hokuto's form. Its sequences are
// commands in ntdlib's common form, with values in ntdlib's units, the same for every console. The archive that the
// file came from stays as the file's native layout: ntdlib's pieces of it. The pieces name the sequences and keep the
// bytes that Hokuto doesn't model yet. The sequences' commands keep the encoder's choices that the console's bytes held
// (ntdlib::commands::Encoding). The binary form stores those choices in the native layout. docs/format.md describes the
// binary form and the text form.

#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/sar/bank_file.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/sar/layout.h"
#include "ntdlib/sound_build.h"

#include "format/dse_places.h"
#include "format/engine.h"
#include "format/engines.h"
#include "format/shared.h"
#include "format/starts.h"

namespace hokuto::format
{

// How the engine mixes: as the console does, or with Hokuto's enhancements.
enum class Mixing : uint8_t
{
    kStrict,
    kEnhanced,
};

// The effects that an aux bus can hold. kI3dl2Reverb is the Switch's I3DL2 reverb. The game runs it on what an aux
// effect reads from the bus. The next four are effects of the Wii U: nw::snd's FxReverbHi, FxReverbStd, FxChorus and
// FxDelay. These classes run the system library's effects on AX's aux buses. The next six are effects of the Wii, from
// the SDK's AXFX library as NW4R SND's classes set them up: FxReverbHi of the builds before 2008 and of 2008, FxChorus,
// FxDelay, and FxReverbStd before 2008 and of 2008. The last five are the effects that the 3DS's sound libraries run on
// the ARM11 over an aux bus: nw::snd's FxReverb and FxDelay, nn::snd's FxReverb and FxDelay, and the version of
// nn::snd's FxReverb that games of 2011 link. The last three are nn::atk's delay, light limiter and reverb, which the
// Switch's audio renderer runs on an aux bus. A file may hold an effect of any console. A player plays only the effects
// of the file's engine.
enum class EffectKind : uint8_t
{
    kI3dl2Reverb,
    kReverbHi,
    kReverbStd,
    kChorus,
    kDelay,
    kWiiReverbHi,
    kWiiReverbHi2008,
    kWiiChorus,
    kWiiDelay,
    kWiiReverbStd,
    kWiiReverbStd2008,
    kCtrReverb,
    kCtrDelay,
    kCtrNnReverb,
    kCtrNnDelay,
    kCtrNnReverb2011,
    kSwitchDelay,
    kSwitchLightLimiter,
    kSwitchReverb,
};

// An effect on an aux bus: its kind, and its parameters in the order of the console's set of them. An I3DL2 reverb has
// the 12 parameters of nn::audio's I3dl2ReverbParameterSet. An effect of the Wii U or the Wii has the fields of its
// class's parameter structure. A reverb's modes are whole numbers. An effect of the 3DS has the fields of its class's
// Param, with a reverb's filter sizes in place of the pointer to them. Its times and sizes are whole numbers, and its
// switches 0 or 1. An effect of nn::atk has the values that its class's setters take, in the order in which the class
// passes them to the renderer, with its times in whole microseconds and its channel mode last.
struct Effect
{
    friend bool operator==(const Effect&, const Effect&) = default;

    EffectKind kind = EffectKind::kI3dl2Reverb;
    std::vector<float> parameters;
};

// The aux buses: A, B and C.
inline constexpr std::size_t kAuxBuses = 3;

// The name of aux bus `bus`: A, B or C.
std::string BusName(std::size_t bus);

// The words before "engine" that name `engine` in a message: GBA's, DSE's, or a driver's name such as Konami's.
std::string EngineWords(Engine engine);

// The highest volume of an aux bus, as a gain: about +6 dB. AX's return volume holds a gain just below 2.
inline constexpr float kMaxAuxVolume = 2.0f;

// A sound of a native archive's tables, with the values that ntdlib reads, in the console's units. A 3DS sound's
// player, player priority and actor player stay at their defaults. The pieces and the fields hold the sound's file and
// where it starts.
struct NativeSound
{
    friend bool operator==(const NativeSound&, const NativeSound&) = default;

    std::string name;
    ntdlib::sar::SoundType kind = ntdlib::sar::SoundType::kUnknown;
    uint32_t player = 0; // the player's item ID
    uint8_t volume = 127;
    uint8_t pan_mode = 0;
    uint8_t pan_curve = 0;
    uint8_t player_priority = 64;
    uint8_t actor_player = 0;

    // A sequence sound's values. Another sound keeps the defaults.
    std::vector<uint32_t> banks; // the item IDs in the bank slots, or 0xFFFFFFFF for an empty slot
    uint32_t tracks = 1;         // the tracks that the sound allocates, a bit each
    uint8_t channel_priority = 64;
    bool release_priority_fix = false;

    uint8_t reverb = 0; // the reverb byte in the header of a GBA song. Only the Sound sections read it
};

// A player of a native archive's tables: its name, and how many sounds it plays at once.
struct NativePlayer
{
    friend bool operator==(const NativePlayer&, const NativePlayer&) = default;

    std::string name;
    uint32_t sound_limit = 0;
};

// What ntdlib reads of a native archive's tables when it stops at the first problem. An item's place in its list gives
// its item ID.
struct NativeTables
{
    friend bool operator==(const NativeTables&, const NativeTables&) = default;

    std::vector<NativeSound> sounds;
    std::vector<std::string> banks;
    std::vector<std::string> wave_archives;
    std::vector<NativePlayer> players;
    std::vector<std::string> groups;
};

// The sizes of the game's archive when Hokuto imported it: the archive's size in bytes, and the size of the files that
// each group of its tables loads, in the order of the groups. A game loads each group into its sound heap, and the
// game's archive fits the heap. An export measures how much the archive and its groups grow from these sizes. An
// archive without tables has no groups' sizes. A group that an edit adds has a size of 0: the game has no such group.
struct GameSizes
{
    friend bool operator==(const GameSizes&, const GameSizes&) = default;

    uint64_t archive = 0;
    std::vector<uint64_t> groups;
};

// A stream of a native archive: a stream file that the archive's file table names outside the archive, such as
// stream/BGM_TITLE.bfstm. A game keeps its streams in files beside its archive. A Hokuto file keeps each one whole, and
// whether the game's file holds the same bytes. An export writes only the streams that the game lacks.
struct NativeStream
{
    friend bool operator==(const NativeStream&, const NativeStream&) = default;

    Shared<std::vector<uint8_t>> bytes = std::vector<uint8_t>();
    bool from_game = true;
};

// A DS cartridge image that contains a sound archive of the DS (SDAT): a file in the file system of the image contains
// the archive at an offset. An export writes the archive there and returns the image (ntdlib::ntr::WithFiles). A set of
// DSE files consists of many files of the image, under their paths, and uses no file or offset. It records where each
// of its files sits in the image (`places`), in the order of the set's files. A file of version 2.0 that a build before
// the record wrote has none, and the export searches the image then. The image keeps its bytes up to the last byte that
// isn't 0xFF. 0xFF bytes follow up to the image's size.
struct Cartridge
{
    friend bool operator==(const Cartridge&, const Cartridge&) = default;

    Shared<std::vector<uint8_t>> image = std::vector<uint8_t>();
    uint32_t size = 0;   // the image's size
    uint32_t file = 0;   // the file that contains the archive, by its ID in the file system
    uint32_t offset = 0; // the archive's offset in the file
    std::vector<DsePlace> places;
};

// A group file that the game keeps beside the archive, cut into ntdlib's pieces as the archive is
// (ntdlib::sar::GroupFileLayout). Its sequence pieces name the file's sequences. A copy there of one of the archive's
// sequence files therefore follows the edits of its sequence. The group's index in the archive's group table names the
// group file. The game's file stays known by its size and its SHA-1. An export writes a group file whose bytes differ
// from the game's.
struct NativeGroupFile
{
    friend bool operator==(const NativeGroupFile&, const NativeGroupFile&) = default;

    std::optional<uint32_t> group; // none when Hokuto couldn't find the group
    uint64_t game_size = 0;
    std::array<uint8_t, 20> game_hash{};
    Shared<std::vector<ntdlib::sar::Piece>> pieces = std::vector<ntdlib::sar::Piece>();
    std::vector<ntdlib::sar::Field> fields;
};

// A run of filler bytes inside a GBA ROM that a song can go into, where the user allows it (NativeArchive::gba_filler).
struct FillerRun
{
    friend bool operator==(const FillerRun&, const FillerRun&) = default;

    uint32_t start = 0;
    uint32_t size = 0;
};

// The room of a list of songs that keeps its place in the ROM, such as on Quintet's driver. The list can grow up to the
// room's end, and the room's fill follows its last song there.
struct DriverRoom
{
    friend bool operator==(const DriverRoom&, const DriverRoom&) = default;

    uint32_t piece = 0; // the first piece after the list: the piece at `end`
    uint32_t end = 0;   // the room's end, from the ROM's start
    uint8_t fill = 0;   // the byte that fills the room after the list
};

// What a ROM of one of the GBA's other drivers keeps beside its pieces (format/drivers.h): the driver's revision, and
// where the songs that move can go. Only ntdlib's cut of the game's ROM can find those places. A driver without
// revisions keeps 0. The native archive keeps the driver's engine.
struct NativeDriver
{
    friend bool operator==(const NativeDriver&, const NativeDriver&) = default;

    uint8_t revision = 0;
    uint32_t free_start = 0;       // where the free space at the ROM's end starts
    uint8_t padding = 0xFF;        // what fills the bytes that the ROM grows by, up to a song
    std::vector<FillerRun> filler; // the runs of filler bytes that a song can go into
    std::vector<DriverRoom> rooms; // the rooms of the lists of songs, on a driver whose songs are in lists
};

// The archive that a file came from, cut into ntdlib's pieces, with the fields of its tables that hold offsets and
// sizes. A sequence piece names one of the file's sequences. The group files that the game keeps beside the archive
// come in the order that ntdlib found them. The tables hold the values that an export writes into the archive. An
// archive whose tables ntdlib can't read without a problem has none. The game's sizes stay as the import measured them,
// whatever the edits change. A file saved before Hokuto kept them has none. The pieces hold most of the archive's
// bytes, and the group files' pieces most of theirs. The copies of an archive share them until an edit changes them.
struct NativeArchive
{
    friend bool operator==(const NativeArchive&, const NativeArchive&) = default;

    // The engine of the console or the driver that the archive came from. ntdlib's module of the engine's family cuts
    // the archive: sar on the later consoles, rsar for the Wii's RSAR, mp2k for a GBA ROM (agblib/mp2k/layout.h), sdat
    // for a DS sound archive (ntdlib/sdat/cut.h), dse for a set of a DS image's DSE files (ntdlib/dse/layout.h), and
    // the driver's module for a ROM of one of the GBA's other drivers (format/drivers.h).
    Engine engine = Engine::kSwitch;

    Shared<std::vector<ntdlib::sar::Piece>> pieces = std::vector<ntdlib::sar::Piece>();
    std::vector<ntdlib::sar::Field> fields;
    std::vector<NativeGroupFile> group_files;
    std::optional<NativeTables> tables;
    std::optional<GameSizes> game_sizes;
    std::map<uint32_t, NativeStream> streams; // by the stream file's ID in the archive's file table

    // In a GBA ROM, whether a song that would make the ROM larger than 32 MiB moves into a run of filler bytes inside
    // the ROM (agblib::mp2k::JoinOptions::filler, and the same option of the other drivers). Nothing shows that the
    // game doesn't read such a run. The user chooses it.
    bool gba_filler = false;

    // In a GBA ROM, the bytes that a note of MusicPlayer2000 reads at most after its code
    // (agblib::mp2k::NoteArguments): 3 for a key, a velocity and an extra length, or 2 for a key and a velocity alone.
    // Metroid Fusion's sequencer reads only those 2. The import reads the count from ntdlib's cut
    // (agblib::mp2k::Layout::note_arguments).
    int gba_note_arguments = 3;

    // In a GBA ROM with MusicPlayer2000 beside another driver, the earliest place of the free space where the songs of
    // MusicPlayer2000 that move go, from the ROM's start (agblib::mp2k::JoinOptions::free_floor). The bytes that the
    // other drivers read lie before it. The file doesn't store it: the reader sets it from the other archives
    // (format/project.h). 0 in a ROM with one driver.
    uint64_t gba_free_floor = 0;

    // On the Wii, the game's build of NW4R SND, from the game's main.dol. Without it, the archive's version gives the
    // build (BuildOfWiiArchive).
    std::optional<ntdlib::SndBuild> wii_build = std::nullopt;

    // On the DS, the cartridge image that contains the archive or the set. An archive that came alone has none.
    std::optional<Cartridge> cartridge = std::nullopt;

    // A GBA ROM with one of the other drivers of the GBA, such as Konami's. The driver's module of ntdlib cuts it
    // (format/drivers.h).
    std::optional<NativeDriver> driver = std::nullopt;
};

// The family of the engine of `native`.
Family FamilyOf(const NativeArchive& native);

// The flavor of the engine of `native`: a later console's flavor, and kNx for the other engines.
ntdlib::sar::Flavor FlavorOf(const NativeArchive& native);

// Throws xsflib::FormatError when `native` came from another engine than `engine`. A file names its engine twice: in
// the ENGN chunk or the engine line, and as the type of its native archive. The readers of both forms refuse a file
// whose two engines differ.
void CheckNativeEngine(Engine engine, const NativeArchive& native);

// Sets the engine of `native` to `engine`. For the engine of a driver, a driver of that engine stays as it is, and any
// other driver is replaced with a new one at revision 0. Any other engine drops the driver. The readers of both forms
// set the engine through this function.
void SetEngine(NativeArchive& native, Engine engine);

// A wave of a wave archive: the wave archive's file ID in the archive's file table, and the wave's index among the wave
// archive's waves.
struct WavePlace
{
    friend auto operator<=>(const WavePlace&, const WavePlace&) = default;

    uint32_t file = 0;
    uint32_t index = 0;
};

// A wave that the user edited: its encoding, the rate that the console plays it at, its loop and the samples that it
// holds. The loop's start and end count samples. A wave plays up to its loop's end, with a loop or without one. The
// samples after it stay in the wave where the user moved the end earlier. A wave from a WAV file, or one that took
// another encoding, also keeps its samples as PCM16: each channel's, as many as the wave holds. Its encoded samples
// then come from them. A wave without them keeps the samples that its wave archive held, in their encoding. The wave
// archive in the archive holds the wave that the model gives (edit/waves.h).
struct WaveModel
{
    friend bool operator==(const WaveModel&, const WaveModel&) = default;

    ntdlib::sar::WaveEncoding encoding = ntdlib::sar::WaveEncoding::kDspAdpcm;
    uint32_t rate = 0;
    bool loop = false;
    uint32_t loop_start = 0;
    uint32_t loop_end = 0;
    uint32_t length = 0; // the samples in each channel
    std::vector<std::vector<int16_t>> samples;
};

// The variables that a game sets through a sound's handle, by their numbers in the commands: nn::atk's player variables
// 0 to 15, its global variables 16 to 31, and the track variables 0 to 15 of every track as 32 to 47. Each starts at -1
// until the game or a command sets it.
inline constexpr int kSceneVariables = 48;

// A change of a variable at a set time while a sound plays, such as the one that a game makes when a race's last lap
// starts. The time counts milliseconds from the sound's start. The engine makes the change at the start of its first
// frame that starts at that time or later.
struct VariableChange
{
    friend bool operator==(const VariableChange&, const VariableChange&) = default;

    uint32_t time = 0;
    uint8_t variable = 0;
    int16_t value = -1;
};

// A scene of a sound: a name, the values that the sound's variables start with, and their changes at set times. A game
// sets them the same way, through the sound's handle. A variable that the scene doesn't start starts at -1. The changes
// come in the order of their times. Two changes at the same time take effect in their order.
struct Scene
{
    friend bool operator==(const Scene&, const Scene&) = default;

    uint32_t sound = 0; // the sound's index in the archive's sound table
    std::string name;
    std::map<uint8_t, int16_t> values; // by the variables' numbers
    std::vector<VariableChange> changes;
};

// A track of a sound: the sound's index in the archive's sound table, and the track's number in its sequence.
struct TrackPlace
{
    friend auto operator<=>(const TrackPlace&, const TrackPlace&) = default;

    uint32_t sound = 0;
    uint8_t track = 0;
};

// A colour that the user gave a track, in 8-bit sRGB.
struct Colour
{
    friend bool operator==(const Colour&, const Colour&) = default;

    uint8_t red = 0;
    uint8_t green = 0;
    uint8_t blue = 0;
};

// An instrument that a MIDI file's notes play: a program from 0 to 127, on MIDI's drum channel, 10, or on another
// channel.
struct MidiInstrument
{
    friend auto operator<=>(const MidiInstrument&, const MidiInstrument&) = default;

    bool drums = false;
    int program = 0;
};

// An instrument map: the voice of a GBA ROM's voice group, from 0 to 127, that each instrument of a MIDI file plays.
using InstrumentMap = std::map<MidiInstrument, int>;

// What plays a note of MIDI's drum channel: a program of a bank, and the key that the note uses.
struct MidiDrumNote
{
    friend bool operator==(const MidiDrumNote&, const MidiDrumNote&) = default;

    int program = 0;
    int key = 0;
};

// What plays each note of MIDI's drum channel, by the note.
using MidiDrumNotes = std::map<int, MidiDrumNote>;

// The instrument map of a bank of the other consoles: the program of the bank that each program of a MIDI file plays,
// and what plays each note of MIDI's drum channel.
struct BankMidiMap
{
    friend bool operator==(const BankMidiMap&, const BankMidiMap&) = default;

    std::map<int, int> programs;
    MidiDrumNotes drum_notes;
};

// The tags of a file or of a sound, such as its title: each key with its value. A key holds lower-case ASCII letters,
// digits and underscores, and starts with a letter. A value isn't empty.
using Tags = std::map<std::string, std::string>;

// The keys that the program offers, in its order. They mean what the same keys of PSF files' tags mean. A file can hold
// any other key too.
inline constexpr std::array<std::string_view, 8> kTagKeys = {"title",   "artist",    "game",   "year",
                                                             "comment", "copyright", "length", "fade"};

// The longest key of a tag, in bytes.
inline constexpr std::size_t kLongestTagKey = 64;

// The ticks where a sound's loop starts and ends.
struct LoopTicks
{
    friend bool operator==(const LoopTicks&, const LoopTicks&) = default;

    uint32_t start = 0;
    uint32_t end = 0;
};

// The lengths of a sound for players, in milliseconds: how long a player plays the sound before the fade, and how long
// the fade lasts. A sound that loops plays its loop `loops` times before the fade. `loop` then gives the ticks where
// the loop that the arrangement shows starts and ends, if the arrangement shows one. A sound that plays on past the
// measure's limit fades without whole loops, and `loops` is 0. A sound that ends has neither loops nor a fade. Its
// length runs to its end. A silent sound never makes a sound. Hokuto measures the lengths (song/lengths.h). The tags
// length and fade go before them.
struct SoundLength
{
    friend bool operator==(const SoundLength&, const SoundLength&) = default;

    uint32_t length = 0;
    uint32_t fade = 0;
    uint8_t loops = 0;
    bool silent = false;
    std::optional<LoopTicks> loop;
};

// A chunk that this version of Hokuto doesn't read. The file keeps it as it was.
struct OtherChunk
{
    friend bool operator==(const OtherChunk&, const OtherChunk&) = default;

    std::string id; // four ASCII characters
    std::vector<uint8_t> bytes;
};

// A controller lane of the Key Editor in a file's view: the kind of command that it shows, and the bus or the LFO that
// the command addresses.
struct ViewLane
{
    friend bool operator==(const ViewLane&, const ViewLane&) = default;

    ntdlib::commands::Kind kind = ntdlib::commands::Kind::kVolume;
    uint8_t index = 0;
};

// The highest number of a track in a file's view: that of a song of DSE's last track. A set of tracks of a view holds a
// bit for each number.
inline constexpr uint8_t kLastViewTrack = 254;
using ViewTracks = std::bitset<kLastViewTrack + 1>;

// The highest number of a track in the fields of a view of version 2.0 (see EditorChunk).
inline constexpr uint8_t kLastOldViewTrack = 31;

// The window in front of the zone of a file's view that the mixer, the Key Editor and the List Editor share. One of
// them shows there at a time.
enum class ViewFront : uint8_t
{
    kMixer,
    kKeyEditor,
    kListEditor,
};

// The program's view of a sound of a file when the file was saved: the sound, the transport, the arrangement and the
// editors. The file opens as it was saved. Players and exports ignore the view. Positions count quarter notes from the
// sound's start. Sizes count points at a display scale of 1. Tracks go by their numbers in the sound's sequence.
struct EditorView
{
    friend bool operator==(const EditorView&, const EditorView&) = default;

    uint32_t sound = 0; // the sound's index in the archive's sound table
    float position = 0.0f;
    float cycle_start = 0.0f;
    float cycle_end = 0.0f;
    bool cycle = false;

    // The arrangement: the width of a beat, the height of a track, the quarter note at the left edge, the track at the
    // top, the selected track, and the tracks that are muted and soloed.
    float beat_width = 0.0f;
    float track_height = 0.0f;
    float left = 0.0f;
    float top = 0.0f;
    std::optional<uint8_t> selected_track;
    ViewTracks muted;
    ViewTracks soloed;

    // The Key Editor: the width of a beat, the height of a key, the quarter note at the left edge, the key at the top,
    // the controller lanes from the top, and the track while the editor is open. The List Editor's track while it's
    // open. The window in front: an editor there that the view leaves closed gives way to the List Editor, then the Key
    // Editor, then the mixer.
    float key_beat_width = 0.0f;
    float key_height = 0.0f;
    float key_left = 0.0f;
    float key_top = 0.0f;
    std::vector<ViewLane> lanes;
    std::optional<uint8_t> key_editor_track;
    std::optional<uint8_t> list_editor_track;
    ViewFront front = ViewFront::kMixer;
};

// A run of bars of one length, in ticks.
struct BarRun
{
    friend bool operator==(const BarRun&, const BarRun&) = default;

    uint32_t length = 0;
    uint32_t count = 0;
};

// What the commands of a track of a timeline don't show (see ConverterHints). NintendoWare's MIDI converter wrote each
// bar of the MIDI file before the song's start as a block of commands at tick 0, without its rests. `opening` gives the
// number of commands in each such block, in order. A bar counts from 0 at the song's start. `kept_inline` lists the
// bars that the converter's rules would call but the converter wrote in the track, and `called` those that the rules
// would leave in the track but the converter called. Both lists rise.
struct TrackHints
{
    friend bool operator==(const TrackHints&, const TrackHints&) = default;

    uint8_t track = 0;
    std::vector<uint32_t> opening;
    std::vector<uint32_t> kept_inline;
    std::vector<uint32_t> called;
};

// What a song of NintendoWare's MIDI converter doesn't show in its commands: its bar lines, as runs of bars from the
// song's start, and its tracks' hints, in the order of their numbers. Bars of the last run's length go on past the runs
// to the end of every track. Hokuto's converter lays the song out again from its commands and these hints
// (edit/converter.h).
struct ConverterHints
{
    friend bool operator==(const ConverterHints&, const ConverterHints&) = default;

    std::vector<BarRun> bars;
    std::vector<TrackHints> tracks;
};

// How a file keeps its archive on disk. kNative keeps the game's archive as the native layout: the pieces of the
// archive's bytes. An export joins them again byte for byte. kModel keeps Hokuto's model of the archive's items, and an
// export lays the archive out as NintendoWare's tools do (format/model.h). In memory, a file of either form holds its
// native archive.
enum class ArchiveForm : uint8_t
{
    kNative,
    kModel,
};

// A Hokuto file. Copies of a file share its sequences and its native archive (see Shared). An edit of a sequence puts a
// new sequence in its place.
struct File
{
    friend bool operator==(const File&, const File&) = default;

    Engine engine = Engine::kSwitch;
    std::map<uint32_t, Engine> sound_engines; // the sounds on another engine, by index in the archive's sound table
    Mixing mixing = Mixing::kStrict;          // the mode of each sound that sound_mixing leaves out
    std::map<uint32_t, Mixing> sound_mixing;  // the sounds in another mode, by index in the archive's sound table
    std::array<std::vector<Effect>, kAuxBuses> aux_effects; // each bus's effects, in the order that they process it
    std::array<float, kAuxBuses> aux_volumes = {1.0f, 1.0f, 1.0f}; // each bus's gain as it joins the output
    std::vector<Scene> scenes;                                     // in the order that they were stored
    std::map<TrackPlace, Colour> track_colours;                    // the tracks that the user gave a colour

    // The instrument maps of the imports of MIDI files into the songs of a GBA ROM, by the address of the voice group
    // that the songs play. The next import into a song of the voice group proposes the map's pairings.
    std::map<uint32_t, InstrumentMap> instrument_maps;

    // The instrument maps of the imports of MIDI files on the other consoles, by the bank's index in the archive's bank
    // table. The next import that uses the bank proposes the map's pairings.
    std::map<uint32_t, BankMidiMap> bank_maps;

    Tags tags;                               // the file's tags
    std::map<uint32_t, Tags> sound_tags;     // each sound's tags, by the sound's index in the archive's sound table
    std::map<uint32_t, SoundLength> lengths; // the sounds' lengths, by their indexes in the archive's sound table

    // How the game starts each sequence sound, and the sound's other states, in the order of the sounds' indexes. A
    // sound's start without a name comes before its states. An import takes them from the lists of known games
    // (GameStarts in format/archive.h). A sound without a start starts as its archive starts it. Playback and every
    // export apply the start without a name.
    std::vector<SoundStart> starts;

    std::vector<Shared<ntdlib::commands::Sequence>> sequences;
    Shared<NativeArchive> native;            // none for a file without a native archive
    ArchiveForm form = ArchiveForm::kNative; // how the file keeps `native` on disk
    std::vector<OtherChunk> other_chunks;    // in the order of the file that held them
    std::optional<EditorView> view;          // the program's view when the file was saved

    // The banks and the waves that the user edited, in Hokuto's model of them: a bank by its file's ID in the archive's
    // file table, and a wave by its place. Each copy of a bank's file in the archive holds the bank that the model lays
    // out, and each wave archive the waves that the models give (edit/banks.h and edit/waves.h). The other banks and
    // waves stay as the game's bytes.
    std::map<uint32_t, Shared<ntdlib::sar::BankFile>> banks;
    std::map<WavePlace, Shared<WaveModel>> waves;

    // The sequences that the program edits as timelines, by their indexes, with their converter's hints. The program
    // edits each other sequence as a program. Nothing when the file doesn't say: the program then sets each sequence's
    // mode from its commands (edit/timelines.h). A file on disk holds each sequence as the console's bytes hold it.
    // While the program edits a timeline, the sequence holds every bar in its track.
    std::optional<std::map<uint32_t, ConverterHints>> timelines;
};

// `sequences` as a file's sequences, each one shared.
std::vector<Shared<ntdlib::commands::Sequence>> ShareSequences(std::vector<ntdlib::commands::Sequence> sequences);

// Copies of the values of `file`'s sequences, for ntdlib's functions that take the sequences in one array.
std::vector<ntdlib::commands::Sequence> CopySequences(const File& file);

// The version that Write gives a file. Read takes every file of major versions 1 and 2. A minor version adds chunks
// that older readers can skip, and numbers that they refuse, such as a new engine. Version 1.0 went out with
// Hokuto 1.0.0. Version 1.1 adds the GBA. Version 1.2 adds two settings of the Switch's archive player to the model
// form. Version 2.0 adds three effects of nn::atk, the starts of the sounds, and the scenes' variables of every track.
// Version 2.1 adds the tracks of a view past track 31. Version 2.2 adds the engine of Rockstar's stream player.
inline constexpr uint16_t kMajorVersion = 2;
inline constexpr uint16_t kMinorVersion = 2;

// The first major version that Read takes.
inline constexpr uint16_t kFirstMajorVersion = 1;

// The first bytes of a file in the binary form.
inline constexpr std::array<uint8_t, 8> kSignature = {0x89, 'H', 'O', 'K', 0x0D, 0x0A, 0x1A, 0x0A};

// Whether Hokuto reads the chunk `id`. A file holds each such chunk once at most.
bool IsHokutoChunk(std::string_view id);

// The chunk that contains an archive of a file with more than one archive (format/project.h): the archive as a file in
// the binary form, without the chunk of the aux buses' effects and volumes, and without the file's tags.
inline constexpr std::string_view kArchiveChunk = "ARCH";

// The chunk that holds the native archive's group files, in both forms.
inline constexpr std::string_view kGroupFilesChunk = "GRPF";

// The bytes of the GRPF chunk of `file`'s native archive: the number of group files, then each one's group, the game's
// size and SHA-1, its pieces and its fields. A sequence's encodings go with its first piece, and NATV comes first.
std::vector<uint8_t> GroupFilesChunk(const File& file);

// The group files that the GRPF chunk `chunk` holds. Their sequence pieces name `sequences`, and take any encodings
// that the chunk holds. A chunk in the form of an earlier Hokuto, the group files whole, gives each group file as one
// run of bytes. Throws xsflib::FormatError with a message for the user if the group files run past the chunk's end, or
// if a piece or a field is damaged.
std::vector<NativeGroupFile> ReadGroupFiles(std::span<const uint8_t> chunk,
                                            std::vector<ntdlib::commands::Sequence>& sequences);

// The chunk that holds the native archive's streams, in both forms.
inline constexpr std::string_view kStreamsChunk = "STRM";

// The bytes of the STRM chunk of `native`: the number of streams, then each one's file ID, its flags, its size and its
// bytes, in the order of the file IDs. Flag 1 marks a stream that the game lacks.
std::vector<uint8_t> StreamsChunk(const NativeArchive& native);

// The chunk that contains the cartridge image of a DS archive, in both forms.
inline constexpr std::string_view kCartridgeChunk = "CART";

// The bytes of the CART chunk of `cartridge`: the ID of the file that contains the archive, the archive's offset in the
// file, the image's size and a reserved 0, then the image's bytes up to the last byte that isn't 0xFF. Throws
// std::invalid_argument for an image of more bytes than its size.
std::vector<uint8_t> CartridgeChunk(const Cartridge& cartridge);

// The cartridge image that the CART chunk `chunk` contains. Throws xsflib::FormatError with a message for the user if
// the image's bytes run past its size or end with 0xFF.
Cartridge ReadCartridge(std::span<const uint8_t> chunk);

// The chunks that hold the models of the banks and the waves that the user edited, in both forms.
inline constexpr std::string_view kBanksChunk = "BANK";
inline constexpr std::string_view kWavesChunk = "WAVE";

// The bytes of the BANK chunk of `file`: the number of banks, then each one's file ID and its model, in the order of
// the file IDs. Throws std::invalid_argument for a bank that the chunk can't hold.
std::vector<uint8_t> BanksChunk(const File& file);

// The banks that the BANK chunk `chunk` holds. Throws xsflib::FormatError with a message for the user if they run past
// the chunk's end, if their file IDs don't rise, if a value is out of its range, or if a bank can't be laid out as
// NintendoWare's tools lay one out.
std::map<uint32_t, Shared<ntdlib::sar::BankFile>> ReadBanks(std::span<const uint8_t> chunk);

// The bytes of the WAVE chunk of `file`: the number of waves, then each one's place and its model, in the order of the
// places. Throws std::invalid_argument for a wave that the chunk can't hold.
std::vector<uint8_t> WavesChunk(const File& file);

// The waves that the WAVE chunk `chunk` holds. Throws xsflib::FormatError with a message for the user if they run past
// the chunk's end, if their places don't rise, or if a wave has an encoding or a flag that a later version of Hokuto
// set.
std::map<WavePlace, Shared<WaveModel>> ReadWaves(std::span<const uint8_t> chunk);

// What's wrong with `wave`, a wave's model, or nothing. Its encoding is DSP-ADPCM, PCM16 or PCM8, and its rate is above
// 0. It holds a sample at least. Its loop ends after its start, at its last sample or before it. A wave without a loop
// starts its loop at 0. Its PCM16 samples, where it holds them, take one or two channels, each of the wave's length.
std::optional<std::string> WaveModelProblem(const WaveModel& wave);

// The streams that the STRM chunk `chunk` holds. Throws xsflib::FormatError with a message for the user if they run
// past the chunk's end, if their file IDs don't rise, or if a stream has a flag that a later version of Hokuto set.
std::map<uint32_t, NativeStream> ReadStreams(std::span<const uint8_t> chunk);

// The binary form of `file`. Throws std::invalid_argument for a file that the form can't hold, such as one whose pieces
// name a sequence that it lacks.
std::vector<uint8_t> Write(const File& file);

// Reads a file in the binary form. Throws xsflib::FormatError with a message for the user for bytes that aren't such a
// file, a damaged file, and a file of a later major version.
File Read(std::span<const uint8_t> bytes);

// Whether `bytes` start as a file in the binary form.
bool IsBinary(std::span<const uint8_t> bytes);

// Whether `item` holds the encoder's choices: its Encoding, but for a kOther command's opcode. The opcode is the
// command. The choices belong to the native archive's sequence file of the item's sequence. On NintendoWare's consoles
// and the Wii, an item can have the choices that HasNwsndChoices checks, and in a GBA ROM those of MP2K that
// HasMp2kChoices checks. In a set of DSE's files, the choices are a note's arguments, whether the note leaves its
// length out, and the bytes of its length.
bool HasChoices(const ntdlib::commands::Command& item);
bool HasNwsndChoices(const ntdlib::commands::Command& item);
bool HasMp2kChoices(const ntdlib::commands::Command& item);

// The choices of an encoder that an item can have, as bits of a set (EncodingChoicesOf): the fields of
// ntdlib::commands::Encoding.
namespace encoding_choices
{
inline constexpr uint8_t kValueBytes = 1 << 0;
inline constexpr uint8_t kUnusedTime = 1 << 1;
inline constexpr uint8_t kUnusedRandom = 1 << 2;
inline constexpr uint8_t kUnusedVariable = 1 << 3;
inline constexpr uint8_t kRepeated = 1 << 4;
inline constexpr uint8_t kArguments = 1 << 5;
inline constexpr uint8_t kLengthCode = 1 << 6;
} // namespace encoding_choices

// The set of the encoder's choices that `item` has (encoding_choices).
uint8_t EncodingChoicesOf(const ntdlib::commands::Command& item);

// The first of `file`'s sequences that holds the encoder's choices and that no sequence file of the native archive or
// its group files names, or nothing. Neither form can hold such a sequence.
std::optional<std::size_t> UnfiledChoices(const File& file);

// The first sequence of `file` that has choices that the kind of its native archive can't store, or nothing: MP2K's
// choices outside a GBA ROM, or the others in one. Neither form can hold such a sequence.
std::optional<std::size_t> ForeignChoices(const File& file);

// What's wrong with `effect`, or nothing. An effect has as many parameters as its kind has, and each one is a finite
// number. A mode is one of its choices (see ChoicesOf).
std::optional<std::string> EffectProblem(const Effect& effect);

// What's wrong with `volume`, an aux bus's volume, or nothing. A volume is a finite number from 0 to kMaxAuxVolume.
std::optional<std::string> AuxVolumeProblem(float volume);

// What's wrong with `scene`, or nothing. A scene sets variables 0 to 47 only, and its changes come in the order of
// their times.
std::optional<std::string> SceneProblem(const Scene& scene);

// What's wrong with the game's sizes of `native`, or nothing. They give a size for each group of the tables, and none
// without tables.
std::optional<std::string> GameSizesProblem(const NativeArchive& native);

// `file` with tag `key` set to `value`: a tag of sound `sound`, or of the file without a sound. An empty value removes
// the tag. A sound whose last tag goes leaves sound_tags.
File WithTag(File file, std::optional<uint32_t> sound, const std::string& key, const std::string& value);

// The mixing mode of sound `sound` of `file`: the sound's mode in sound_mixing, or else the file's.
Mixing MixingOf(const File& file, uint32_t sound);

// What's wrong with `start`, or nothing. A start quiets, gives a volume to and sets a variable of tracks 0 to 31 only.
// A volume, a ratio and a send is a finite number of 0 or more, and a send is 1 at most. It sets variables 0 to 47, and
// a track only for a track variable. Its variables come in the order of their times, and set each variable of a track,
// or of every track, once at time 0. A variable of a single track changes only at time 0.
std::optional<std::string> StartProblem(const SoundStart& start);

// Whether `start` changes a track variable of a single track after the sound's start, which only a later version of
// the format reads.
bool HasTimedTrackVariable(const SoundStart& start);

// The start of sound `sound` of `file` without a name, or the start that sets nothing.
SoundStart StartOf(const File& file, uint32_t sound);

// `file` with `start` as the start of its sound with its name, in place of the start that the file had. A start without
// a name that sets nothing leaves the file. A new start goes after the starts of the sounds before it: a start without
// a name before the sound's other states, and a state after them.
File WithStart(File file, SoundStart start);

// `file` with sound `sound` in mixing mode `mixing`. sound_mixing holds the sound only when its mode differs from the
// file's.
File WithMixing(File file, uint32_t sound, Mixing mixing);

// `file` with every sound in mixing mode `mixing`.
File WithMixing(File file, Mixing mixing);

// Why Hokuto can't play the sounds of a file of `engine` in mixing mode `mixing`, or nothing when it can. AX's
// microcode mixes the Wii's sounds. Hokuto has no enhanced mixing for the Wii yet. A file can still hold a mode that
// Hokuto refuses.
std::optional<std::string> MixingRefused(Engine engine, Mixing mixing);

// The reason that MixingRefused gives for the Wii. A check finds the reason by these words.
inline constexpr char kStrictMixingOnly[] = "The Wii plays in strict mixing only.";

// The engine that plays sound `sound` of `file`: the sound's engine in sound_engines, or else the file's.
Engine EngineOf(const File& file, uint32_t sound);

// `file` with sound `sound` on `engine`. sound_engines holds the sound only when its engine differs from the file's.
// Hokuto plays a sound on another engine as that console plays the sound's conversion for it (edit/other_console.h).
// The archive keeps the sound for the file's engine.
File WithEngine(File file, uint32_t sound, Engine engine);

// What's wrong with `length`, a sound's lengths, or nothing. Only a sound with loops has a loop's ticks, and its loop
// ends after its start.
std::optional<std::string> LengthProblem(const SoundLength& length);

// `after`, the file after an edit of `before`, without its lengths when the edit can change what a sound plays: when it
// changes the engine, the mixer, a sequence, the native archive or the starts. Hokuto then measures the lengths again
// (song/lengths.h). The lengths come from strict mixing, and a change of a mixing mode keeps them.
File WithoutStaleLengths(const File& before, File after);

// What's wrong with a tag of key `key` and value `value`, or nothing. A key holds 1 to kLongestTagKey lower-case ASCII
// letters, digits and underscores, and starts with a letter. A value isn't empty.
std::optional<std::string> TagProblem(std::string_view key, std::string_view value);

// What's wrong with the timelines of `file`, or nothing. Each names a sequence of the file. Its runs of bars have a
// length and a number of bars above 0. Its tracks' hints come in the order of their tracks' numbers, a track once at
// most, and each list of bars rises.
std::optional<std::string> TimelinesProblem(const File& file);

// What's wrong with `view`, or nothing. Its numbers are finite, and its sizes above 0. Its tracks' numbers run from 0
// to kLastViewTrack.
std::optional<std::string> ViewProblem(const EditorView& view);

// What's wrong with `field` of `native` with the sequences `sequences`, or nothing. A field lies inside a run of bytes.
// Its places name a byte of a run, the start of any piece, an item of a sequence file, or the archive's end. A place at
// the end can count bytes past it. A field can also name two items of one sequence, without a piece
// (ntdlib::sar::Place::sequence).
std::optional<std::string> FieldProblem(const NativeArchive& native,
                                        std::span<const ntdlib::commands::Sequence> sequences,
                                        const ntdlib::sar::Field& field);

// What's wrong with `field` among `pieces`, the pieces of an archive or of a group file, or nothing, by the rules of
// the native archive's fields.
std::optional<std::string> FieldProblem(std::span<const ntdlib::sar::Piece> pieces,
                                        std::span<const ntdlib::commands::Sequence> sequences,
                                        const ntdlib::sar::Field& field);

// The CRC-32 of `bytes`: the CRC that zlib and PNG use.
uint32_t Crc32(std::span<const uint8_t> bytes);

} // namespace hokuto::format
