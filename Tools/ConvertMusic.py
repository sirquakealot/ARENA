# The main menu music (cg_menuMusic): an mp3 of your own converted to baseq3/music/mainmenu.ogg (the game plays ogg/wav).
# Private: the music stays on this PC (baseq3 is never packaged).
#   python Tools/ConvertMusic.py "<file.mp3>"
import os
import sys

import soundfile as sf

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "baseq3", "music", "mainmenu.ogg")


def main():
    src = sys.argv[1]
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with sf.SoundFile(src) as inp, sf.SoundFile(OUT, "w", inp.samplerate, inp.channels, format="OGG", subtype="VORBIS") as out:
        # in blocks: libsndfile's Vorbis writer crashes on one huge buffer
        for block in inp.blocks(blocksize=8192):
            out.write(block)
        print("%s: %.0f s, %d Hz" % (OUT, inp.frames / inp.samplerate, inp.samplerate))


if __name__ == "__main__":
    main()
