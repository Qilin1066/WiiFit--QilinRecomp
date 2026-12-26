#!/usr/bin/env python3
"""Run the actual Android overlay's pointer model on a desktop JVM."""
import argparse
from pathlib import Path
import subprocess
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--javac', default='javac')
p.add_argument('--java', default='java')
a=p.parse_args()
root=Path(__file__).resolve().parents[2]
# (Path.of is Android 14's: compiled against that platform it passes, and then isn't there on Android 13.)
for file in (root/'tools/player-kit/android/app/src/main/java').rglob('*.java'):
    if 'Path.of(' in file.read_text(encoding='utf-8'): raise SystemExit(f"{file}: Path.of isn't there on Android 13, File.toPath is")
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run([a.javac,'-encoding','UTF-8','-d',tmp,
                    str(root/'tools/player-kit/android/app/src/main/java/io/github/qilin1066/wiifit/TouchLayout.java'),
                    str(root/'tools/tests/android/TouchLayoutTest.java'),
                    str(root/'tools/player-kit/android/app/src/main/java/io/github/qilin1066/wiifit/SaveArchive.java'),
                    str(root/'tools/player-kit/android/app/src/main/java/io/github/qilin1066/wiifit/WholeZip.java'),
                    str(root/'tools/tests/android/SaveArchiveTest.java')],check=True)
    subprocess.run([a.java,'-cp',tmp,'io.github.qilin1066.wiifit.TouchLayoutTest'],check=True)
    # The saves zip: exported, imported over other saves, and foreign or unsafe zips refused (SaveArchive.java).
    subprocess.run([a.java,'-cp',tmp,'io.github.qilin1066.wiifit.SaveArchiveTest'],check=True)
    # A card or drive taken out, told as that (LostSource).
    subprocess.run([a.javac,'-encoding','UTF-8','-d',tmp,
                    str(root/'tools/player-kit/android/app/src/main/java/io/github/qilin1066/wiifit/LostSource.java'),
                    str(root/'tools/tests/android/LostSourceTest.java')],check=True)
    subprocess.run([a.java,'-cp',tmp,'io.github.qilin1066.wiifit.LostSourceTest'],check=True)
    # What a power cut or a program Android ends would spoil (Durable).
    subprocess.run([a.javac,'-encoding','UTF-8','-d',tmp,
                    str(root/'tools/player-kit/android/app/src/main/java/io/github/qilin1066/wiifit/Durable.java'),
                    str(root/'tools/tests/android/DurableTest.java')],check=True)
    subprocess.run([a.java,'-Dqilin.pause=1','-cp',tmp,'io.github.qilin1066.wiifit.DurableTest'],check=True)
    # What is compiled already and stays for the next update, and how many files are compiled at once.
    names=('ObjectCache','ObjectKeys','CompileRoom')
    subprocess.run([a.javac,'-encoding','UTF-8','-d',tmp,
                    *(str(root/'tools/player-kit/android/app/src/main/java/io/github/qilin1066/wiifit'/(n+'.java')) for n in names),
                    *(str(root/'tools/tests/android'/(n+'Test.java')) for n in names)],check=True)
    for n in names: subprocess.run([a.java,'-cp',tmp,'io.github.qilin1066.wiifit.'+n+'Test'],check=True)
