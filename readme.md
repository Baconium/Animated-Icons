# Animated Icons

Animated Icons adds support for animated gif's and webp's to Geometry Dash. Think of this mod as an unofficial "addon" to hiimjasmine00's More Icons mod, as Animated Icons basically just hooks its UI and adds support for, well, animated icons.

There's two coloring types, either original coloring or gd coloring. Original preserves the color of the gif/webp, while gd uses the gd coloring scheme. GD coloring requires a plist file like a static icon, while original coloring only needs the gif/webp itself. If you already know how to make a custom static icon with a proper plist, you also know how to make an animated icon with a proper plist as its the exact same format.

## GDI files

The lab boys at Baconium Enterprises have invented a new filetype to go along with this mod, .gdi (Geometry Dash Icon) files! They are not required, but they make sharing icons much easier. GDI files also support static png's.

GDI files are incredibly simple too, it's just a renamed zip file containing the uhd texture/animation, plist, and a manifest file. The manifest file MUST be named 'manifest.json', and must contain a gdi-version, name, gamemode, colors, image, and quality field. It can also optionally contain a plist field for gd colored icons.

Don't feel like creating your gdi files manually? Me either! I don't wanna accidentally forget a comma after my gamemode field, thinking is hard. So, instead of worrying about doing it yourself, the GitHub repository for this mod contains a handy script called 'makegdi.py'. Just give it your icon's info, and it'll automatically generate the gdi for you! Wow! It even supports filetypes other than png/gif/webp because it automatically converts it all to webp anyways! Thanks pillow!
