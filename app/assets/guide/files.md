# Files and other programs

AIO-CAD's own files end in `.aiocad`. They keep everything. A newer version of the app opens the files of an older one, but not always the other way round.

## Opening

**Open…** (on a phone, **Import…**) takes:

- `.aiocad`
- DXF and DWG, as a new drawing. A report says what AIO-CAD doesn't know. What it doesn't know in a DXF file stays in the document, and is written again when you export DXF.
- STEP, IGES, STL and OBJ, as a new part.

## Exporting

**Export…** in the menu lists all formats, with what each is for.

- **PDF** to print, true to scale.
- **DXF** for other drawing programs. This is the one to send if you don't know. Sheets become layouts.
- **DWG**, for AutoCAD. It is experimental: check the result, and send DXF where you can.
- **SVG** and **PNG**: pictures.
- **STEP** for other 3D programs. **IGES** for old ones.
- **STL** for 3D printing. **OBJ** and **glTF** for programs that show or render models.

If something couldn't be written, a report lists it.

## What gets lost

Other formats don't know everything that is in an `.aiocad` file. Walls become lines, the steps of a part become a finished solid, and rules are left out. So keep the `.aiocad` file, whatever else you send.
