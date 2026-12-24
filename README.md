<p align="center"><img src="banner.png" alt="Radio VI: request songs, add your own music and choose how often each song plays on Flash FM" width="100%"></p>

# Radio VI

Take over **Flash FM** inside the game: request a song and it plays next, put **your own music** on the station and choose how often each song plays. All in a small menu, with the controller or the keyboard.

**[⬇ Download the mod](../../releases/latest)**

> Fan project, **unofficial**. It is not affiliated with the makers of the game, nor with any artist or record label.

## What it does

- **Request a song:** pick one on the list and it is the very next song on the radio, right after the one that is playing. Up to 16 can wait in line.
- **Add your own music:** choose a file on your PC, check the names, and the song is on Flash FM, with its title and artist on the game's screen. You need no other program. See [which files it accepts](#files-it-accepts).
- **Choose how often each song plays:** from never to four times as often.
- **Search:** the list gets shorter as you type, by song or by artist. A small keyboard shows up for the controller.
- **New songs:** some songs of the station only open as the story goes on. They have a padlock on the list, and a notice shows up when one opens.
- **Dressed for the season:** red and white with snow in December, orange and black with pumpkins in October.
- **It does not change the game's files:** the mod lives in the `mods` folder. Delete it and everything goes back to normal.

**No music comes with the mod.** The list starts with the 83 songs Flash FM already has in the game. Anything else is up to you.

<p align="center"><img src="screens.png" alt="Four pages of the menu: the list of songs, the search, the choice of a music file and the names of the new song" width="100%"></p>

## What you need

- Windows 10 or 11, 64-bit (tested on Windows 11)
- A controller, or just the keyboard
- Your game already set up for mods, with a `mods` folder

## Install

1. Download the `Radio-VI` zip from [Releases](../../releases/latest) (not "Source code") and extract it.
2. With the game closed, copy the file `RadioVI.dll` and the whole `RadioVI` folder to the game's `mods` folder.
3. Open the game and tune in to Flash FM. Done!

## How to use it

Hold <kbd>RB</kbd> and press <kbd>←</kbd> on the D-pad to open the menu (or <kbd>F3</kbd> on the keyboard).

### Request a song

1. Go to the song with <kbd>↑</kbd> and <kbd>↓</kbd>.
2. Press <kbd>X</kbd>. It gets the mark **NEXT**, or its place in the line, and plays when the song on the air ends.
3. Changed your mind? Press <kbd>X</kbd> on it again.

### Add your own music

1. Go up past the first song, to the search bar, then <kbd>→</kbd> to the **+**. Press <kbd>A</kbd>.
2. Choose the file. The newest music files of your PC come first, then your folders and disks.
3. Check the name of the song and of the artist, and pick **Add to FLASH FM**.

It takes less than half a minute and goes on even if you close the menu. A notice tells you when the song is ready. From then on it has a check mark on the list, and you can request it and choose how often it plays, like any other.

To change its names or remove it, select it and press <kbd>Start</kbd>. If you delete its file from the `RadioVI\added` folder instead, it leaves the list by itself.

### Choose how often a song plays

1. Select the song and press <kbd>←</kbd> or <kbd>→</kbd>: Never, 0.25x, 0.5x, 1x, 2x, 3x or 4x.
2. Press <kbd>A</kbd> to save.

The radio picks its songs in advance, so one or two more may still play before the change counts.

## Files it accepts

| Type | Files |
|---|---|
| **MP3** | `.mp3` |
| **AAC** and **Apple Lossless** (ALAC) | `.m4a`, `.m4b`, `.aac` |
| **FLAC** | `.flac` |
| **WAV** | `.wav` (16, 24 or 32 bits) |
| **WMA** | `.wma` |
| **Opus** | `.opus`, `.ogg` |
| **WebM** and **Matroska** audio | `.webm`, `.mka` |

**Not accepted:** `.ogg` with Vorbis inside, `.aiff`, videos such as `.mp4`, and files with copy protection. Convert them to MP3 or FLAC first.

- **Length:** from 5 seconds to **3 minutes and 51 seconds**. Longer songs also work: they end at 3:51 with a soft fade-out.
- **Quality:** any sample rate, mono, stereo or surround. The mod turns it into what the radio plays: 48 kHz stereo, at 160 kbit/s.
- **Volume:** adjusted by itself, so that your song is about as loud as the others. Silence at the start and at the end is left out.
- **Names:** up to 60 letters for the song and 60 for the artist. The mod suggests them from the file, and you can change them.
- **Your files stay as they are:** the mod only reads them and keeps its own copy in `RadioVI\added`, about 1.2 MB per minute. Once the song is added, you can move or delete the original file.

Windows itself reads the files, and all of the types above were tested on Windows 11. If yours can't read one of them, convert the song to MP3. On the "N" editions of Windows, turn on the free **Media Feature Pack** first, in the optional features of Windows.

## Controls

| Controller | Keyboard | What it does |
|---|---|---|
| <kbd>RB</kbd> + D-pad <kbd>←</kbd> | <kbd>F3</kbd> | Opens and closes the menu |
| D-pad <kbd>↑</kbd> <kbd>↓</kbd> | <kbd>↑</kbd> <kbd>↓</kbd> | Goes from song to song |
| D-pad <kbd>←</kbd> <kbd>→</kbd> | <kbd>←</kbd> <kbd>→</kbd> | Changes how often the song plays |
| <kbd>A</kbd> | <kbd>Enter</kbd> | Saves the changes, and picks a button |
| <kbd>X</kbd> | <kbd>Insert</kbd> | Requests the song, or takes the request back |
| <kbd>Y</kbd> | <kbd>Home</kbd> | Search |
| <kbd>Start</kbd> | <kbd>Delete</kbd> | On a song you added: change its names or remove it |
| <kbd>B</kbd> | <kbd>Backspace</kbd> | Goes back, and closes the menu |

On the small keyboard, <kbd>A</kbd> types, <kbd>X</kbd> deletes, <kbd>Y</kbd> is the space and <kbd>B</kbd> closes it. You can also type on the real keyboard: press <kbd>Enter</kbd> when you are done.

The game does not get these buttons while the menu is open.

<p align="center"><img src="themes.png" alt="The menu and the notices in December, with snow, and in October, with pumpkins" width="100%"></p>

## Settings

Open `RadioVI\RadioVI.ini` in Notepad. The changes count as soon as you save the file, even while the game is running.

| Setting | What it does |
|---|---|
| `On` | `0` lets the radio choose its songs as it always did |
| `Songs before repeat` | How many other songs play before one may repeat (40, at most 60) |
| `Save notice` | `0` hides the notice that shows up after saving |
| `Theme` | `auto` follows the calendar. Or always `normal`, `christmas` or `halloween` |
| `Notice volume` | How loud the sounds of the notices are, from 0 to 100 |

Below `[Songs]` are the same numbers you change in the menu. There, any number works.

## If something goes wrong

- **The menu does not open:** check that `RadioVI.dll` and the `RadioVI` folder are side by side in the `mods` folder.
- **The menu opens, but the radio stays the same:** the mod was made for one specific version of the game. On any other version it notices that and changes nothing, so that nothing breaks.
- **"This file can't be read":** the type is not on the [list](#files-it-accepts), or the file is damaged. Convert it to MP3 and try again.
- **"Windows can't read music files here":** turn on the Media Feature Pack, in the optional features of Windows.
- **"FLASH FM can't play this song right now":** the station does not have that song available at the moment. Try again later.
- **The request is taking long:** some missions hold the station. Your song plays when it is free again.
- **The antivirus complained:** the mod is not digitally signed, so Windows may not trust it. Only download it from this page and do not turn off your protection. If in doubt, delete the mod, or build it yourself from the source code.
- **Something else:** what happened is written in `RadioVI\logs\radio.log`.

## Remove

With the game closed, delete the file `RadioVI.dll` and the folder `RadioVI` from the `mods` folder. The songs you added are in `RadioVI\added`: keep that folder if you plan to install the mod again.

## Open source

All the code of the mod is on this page. It is one DLL, written in C and loaded by the game together with your other mods. It works in memory, only while the game is running, does not use the internet and collects nothing.

An added song plays in the place of one of the station's own, "Green Light": the game believes it is playing that one, and the mod hands it your sound instead. That is why the volume, the pause and the sound of the car work as with any other song. "Green Light" itself keeps playing too.

| File | What is in it |
|---|---|
| `src/radiovi.c` | Where the mod starts, and the settings |
| `src/songs.c`, `src/songs_gen.h` | The list of songs, and the search |
| `src/draw.c`, `src/queue.c` | How the next song is chosen, and the requests |
| `src/sound.c`, `src/guest.c`, `src/names.c` | How an added song gets on the air, with its names on the screen |
| `src/add.c`, `src/opus.c` | Turns a music file into what the radio plays |
| `src/celt_tables.h`, `src/celt_tables.c` | The numbers `opus.c` needs, and the program that made them |
| `src/jobs.c` | Folders, files and names, without making the game wait |
| `src/menu.c`, `src/menudraw.c` | The menu |
| `src/keys.c`, `src/pad.c` | The small keyboard, and the buttons |
| `src/toast.c`, `src/chime.c` | The notices and their sounds, made from scratch |
| `src/theme.c`, `src/canvas.c` | Colors, snow, pumpkins and drawing |
| `src/save.c` | Writes your choices to `RadioVI.ini` |
| `src/hooks.c` | Connects the mod to the running game |
| `package` | The settings, the READ ME and `host.rvp`, which go in the zip |

`host.rvp` has no sound in it. It is a list of numbers that lets the mod know which part of "Green Light" the game is playing.

### Build it yourself

1. Download the code of this page, extract it and make a folder named `tools` inside it.
2. Download [Zig 0.17.1](https://ziglang.org/download/) for Windows (x86_64) and extract it inside `tools`.
3. Open PowerShell in the folder of the project and run:

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

The finished zip comes out in the `build` folder.

## License and credits

Radio VI is free software, under the [GNU GPL v3.0 or later](LICENSE). You can use it, study it, change it and share it. If you share a changed version, share its code under the same license.

The part that makes Opus sound was written for this mod from the public description of the format, [RFC 6716](https://www.rfc-editor.org/rfc/rfc6716), with tables of its reference code (BSD license). The notice is in [THIRD-PARTY.txt](THIRD-PARTY.txt).

## Good to know

- The mod includes no music and no files of the game.
- Only add music you have the right to use. If you stream or record, your songs are heard there too.
- The names of songs, artists and the station belong to their owners. They are here only to say what is on the list.
- Use it at your own risk.
