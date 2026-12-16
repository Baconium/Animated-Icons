import argparse
import shutil
import json
import tempfile
import os
from pathlib import Path

from PIL import Image

args = argparse.ArgumentParser(description="create gdi file for the Animated Icons mod for Geometry Dash")
args.add_argument("image", help="path to image file")
args.add_argument("-p", "--plist", help="path to plist file. If not specified, the icon will use original colors.", default=None)
args.add_argument("-o", "--output", help="path to output gdi file to (default: [name].gdi in the current directory)", default=None)
args.add_argument("-g", "--gamemode", help="icons gamemode", default="none", choices=["none", "cube", "ship", "ball", "ufo", "wave", "robot", "spider", "swing", "jetpack", "icon", "rocket", "bird", "dart", "swingcopter"])
args.add_argument("-c", "--color", help="color rendering type", default=None, choices=["gd", "original"])
args.add_argument("-q", "--quality", help="quality of the icon", default="uhd", choices=["sd", "hd", "uhd"])
args.add_argument("-n", "--name", help="name of the icon", default=None)

args = args.parse_args()
# epic wall of if statements
if args.gamemode == "icon":
    args.gamemode = "cube"
if args.gamemode == "rocket":
    args.gamemode = "ship"
if args.gamemode == "bird":
    args.gamemode = "ufo"
if args.gamemode == "dart":
    args.gamemode = "wave"
if args.gamemode == "swingcopter":
    args.gamemode = "swing"

if args.plist == None:

    if args.color == "gd":
        print("WARNING: no plist file was specified, but color was set to gd. this will fall back to original instead")
    args.color = "original"

if args.gamemode == "none" and args.plist is not None:
    print("WARNING: no gamemode type was selected, but a plist file was provided. the plist file will be ignored.")
    args.plist = None
    args.color = "original"

if args.name == None:

    if args.gamemode != "none":
        args.name = args.gamemode

    else:
        args.name = "icon"

if args.output == None:
    args.output = args.name + ".gdi"
elif not args.output.endswith(".gdi"):
    args.output += ".gdi"

if args.color is None:

    if args.plist is not None:
        args.color = "gd"

    else:
        args.color = "original"

temp = Path(tempfile.mkdtemp(prefix="gdi-"))

with Image.open(args.image) as image:
    image.save(Path(temp) / "icon.webp", format="WEBP", lossless=True)

if args.plist is not None:
    shutil.copy(args.plist, temp/Path("icon.plist"))    
    manifestData = {
        "gdi-version": 1,
        "name": args.name,
        "gamemode": args.gamemode,
        "colors": args.color,
        "image": "icon.webp",
        "plist": "icon.plist",
        "quality": args.quality
    }

else:
    manifestData = {
        "gdi-version": 1,
        "name": args.name,
        "gamemode": args.gamemode,
        "colors": args.color,
        "image": "icon.webp",
        "quality": args.quality
    }

with open(os.path.join(temp, "manifest.json"), "w") as f:
    json.dump(manifestData, f, indent=4)

zip = shutil.make_archive(args.output.removesuffix(".gdi"), "zip", temp)
os.replace(zip, args.output)
shutil.rmtree(temp)

print("Created " + args.output)
