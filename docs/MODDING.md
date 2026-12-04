# Making mods and rosters for bardown

NHL 14 checks for a loose copy of a file before it reads that file from its disc archives. bardown points
that check at a `mods` folder, so a mod is just a folder of files laid out the way the game's archives lay
them out. No code is patched and nothing on the disc changes. Delete the folder and the game is back to
normal.

bardown only does the loading. It doesn't come with rosters or editors, and I'm not going to build them. If
you make a roster editor or a texture tool for this, put it out there and I'll gladly link it.

What's been tested: roster edits in `db/nhlng.db`, load order, two mods with the same file, and a full
match with mods in. Other kinds of files (textures, models, audio, the UI) go through the same check, but
nobody has made one yet, so they are untested.

## Where the mods folder is

`mods` sits next to `userdata` and `logs`:

- Linux AppImage: the folder the AppImage is in.
- Windows: the folder `bardown.exe` is in. If Windows won't let bardown write there, everything lives in
  `%LOCALAPPDATA%\bardown` instead, `mods` included. Paste that into File Explorer's address bar to get
  there.
- macOS: `~/Library/Application Support/bardown`.

bardown creates the folder the first time it starts.

## Getting the game's files out

[`tools/bigextract.py`](../tools/bigextract.py) reads NHL 14's
`.big` archives. It's one file, it only needs Python 3 (on Windows, get it from python.org), and it never
writes to the archives. Point it at the folder bardown extracted the game into (the `game` folder next to
bardown, or wherever you pointed it on the first start):

```sh
python3 bigextract.py find game nhlng                         # which archive has a file
python3 bigextract.py list game/cacheboot.big                 # everything in one archive
python3 bigextract.py extract game/cacheboot.big out db/      # only paths containing db/
```

The path a file has inside the archive is the path it needs inside your mod. `db/nhlng.db` from
`cacheboot.big` goes in `mods/<your mod>/db/nhlng.db`.

Files come out byte for byte as the archive stores them, which is exactly what the game reads. A lot of them
start with `chunklzx`: that's EA's compression, and the game unpacks it itself. To edit one of those you'll
need something that decodes it first. Whether the game also takes an already unpacked copy hasn't been
tested.

## Making a roster

The roster is `db/nhlng.db` in `cacheboot.big`, in EA's "DB" database format. Its schema is right next to
it: `db/nhlng-meta.xml`, which gives every table and field its real name. Inside the `.db` they only have
four-letter codes, and the XML is how you translate them. The player names, for instance, are the table
`ewGB`, which the XML calls `playernames`, field `syIv` (`name`).

Extract both files:

```sh
python3 bigextract.py extract game/cacheboot.big out nhlng
```

To look inside, [`tools/analysis/tdb.py`](../tools/analysis/tdb.py) lists the tables, dumps records and
finds where a piece of text lives:

```sh
python3 tdb.py tables out/db/nhlng.db
python3 tdb.py find out/db/nhlng.db Luongo
python3 tdb.py dump out/db/nhlng.db ewGB 20
```

The simplest edit is a name of the same length, done in any hex editor: "Luongo" to "Modded" turns him into
Roberto Modded in Creation Zone > Edit Player. Anything beyond that (longer names, ratings, trades, new
players) needs an editor that understands the DB format and writes it back correctly. There isn't one in
bardown. The XML calls it a "t3db" database, and EA's other sports games of that era used DB files too, so
editors from those communities may be a starting point. None of them has been tried here.

## Trying a mod

1. Put the folder in `mods`: `mods/my-roster/db/nhlng.db`.
2. Start bardown and check the newest log in `logs`. It lists what loaded:

   ```
   [mods] 1. my-roster (1 files)
   ```

3. Go look at what you changed in the game.

Nothing in the log means bardown didn't find the folder. Check that the mod is a folder inside `mods`, not
loose files sitting in `mods` itself.

## Load order

Mods load alphabetically, and when two of them have the same file, the one that loads later wins. To pick
the order, list the folders in `mods/order.txt`, one per line. Lines further down win:

```
# base roster first, my line changes on top
big-roster-update
my-line-changes
```

Folders the list doesn't mention load before the ones it does. Anything after a `#` is ignored. To turn a
mod off, move its folder out of `mods`. The log names every file that more than one mod has, and which mod
it came from.

The game keeps a few files of its own in the `cache/guest` folder (highlights, a version file, ad images).
Those always win over mods, and if one of them hides a mod's file the log says so. Don't put copies of
those in a mod: the game can't write over a file a mod supplies, and its own saves would stop working.

## Sharing a mod

Zip the mod's folder itself, so the zip opens to `my-roster/db/nhlng.db` and people can drop it straight
into `mods`. Put only the files you changed in it, not whole archives. A short readme inside helps:
what it changes, which files it has, and whether it needs another mod loaded first.

Host it wherever you like: a forum, Nexus, a Discord, your own site. Please don't attach mods to bardown's
issues or pull requests. Rosters and textures are edited game data, and the repo stays clean of game data
(see [CONTRIBUTING](../CONTRIBUTING.md)). Links to your mod are fine anywhere.

Mods are for the base Xbox 360 disc (title ID `454109BE`, no title update), the only version bardown runs.

## What doesn't work

- Code changes. The game is compiled into bardown, so a mod can only swap files, not behavior that lives
  in the code. The game's own tuning values are under F1 > NHL 14.
- A folder that only exists in a mod is read-only to the game. It only writes in a couple of places, so
  this hasn't come up.
- If the game ever lists a folder's contents, it sees one layer, not the mods merged together. Opening a
  file by name works through every layer.
