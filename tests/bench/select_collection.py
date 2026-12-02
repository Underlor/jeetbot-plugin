"""Selects the scene collection OBS opens at its next start. usage: select_collection.py <obs config dir> <name>

OBS 32 and newer keep the selection in user.ini, OBS 31 in global.ini; both are written."""
import configparser
import sys

config, name = sys.argv[1], sys.argv[2]
for f in ("user.ini", "global.ini"):
    path = f"{config}/{f}"
    cp = configparser.ConfigParser(interpolation=None)
    cp.optionxform = str
    cp.read(path)
    if "Basic" not in cp:
        cp["Basic"] = {}
    cp["Basic"]["SceneCollection"] = name
    cp["Basic"]["SceneCollectionFile"] = name
    with open(path, "w") as out:
        cp.write(out, space_around_delimiters=False)
