# Drawing

This is about **Draft** mode. The same tools draw sketches for parts, and they are there in **Plan** mode as well.

## Points

A tool asks for points. You can:

- **Tap or click.** Near an end, a middle or a centre, the point jumps onto it, and a mark shows which. **Object snap (F3)** turns that on and off.
- **Type.** `3000,2000` is a point. `@500,0` is 500 to the right of the last one. `@4000<30` is 4000 away at 30 degrees. A plain number goes that far towards the pointer.

On a phone, **Keyboard** opens the line to type in. **Offset cursor above the finger** puts the crosshair where your finger doesn't hide it.

**Ortho (F8)** keeps lines level or upright. **Polar tracking (F10)** follows common angles. **Grid snap (F9)** keeps to the grid.

Enter, or **Finish**, ends a tool. Esc leaves it. A right click or a long press offers the last tool again.

## Tools by name

Every tool also has a short name to type, the same as in other CAD programs: `l` for a line, `c` for a circle, `rec` for a rectangle, `m` to move, `tr` to trim. **Keys and gestures** lists them all.

## Drawing and changing

- **Line**, **Polyline**, **Circle**, **Arc**, **Rectangle**, **Ellipse**, **Spline**, **Polygon**, **Slot**, **Point**, **Text**.
- **Move**, **Copy**, **Rotate**, **Scale**, **Mirror**: select first or when asked, then follow the prompts.
- **Offset** draws the same shape a distance away. **Trim** cuts pieces off at other objects, **Extend** lengthens them, and **Fillet** rounds a corner.
- **Chamfer** cuts a corner off, by one distance or two. **Break** takes a piece out between two points; the same point twice only parts the object. **Join** makes one object of lines, arcs and polylines that meet.
- **Array** repeats what is selected in rows and columns, or around a point.
- **Match properties** gives the look of one object to others: layer, colour, line type and line weight, and for objects of the same kind also things like the size of a text.
- Drag the squares on a selected object to change its shape.
- **Hatch** fills a closed area. The hatch follows when you change the area.

**Properties** shows every number of what is selected, to change by typing.

## Copy and paste

Select objects and press Ctrl+C, or Ctrl+X to take them away. On a Mac it is ⌘. With a finger, press long on an object: **Cut**, **Copy to clipboard** and **Paste** are in its menu.

Ctrl+V hangs the copy on the pointer by its lower left corner. Click where it goes, or type a point. **Original place** puts it where it was, which is what you want for a second drawing with the same origin.

You can paste into another drawing, too: open it, or go to its tab. Layers, blocks, dimension styles, fonts and pictures come along if they aren't there yet. What can't go where you paste is left out, and the app says how much that was. Views on sheets, parts and assemblies can't be copied this way.

The clipboard is AIO-CAD's own. Other programs don't see it; use [a file](files.md) for those.

## Layers and groups

New objects go on the layer you chose in **Layers**. A layer has a colour, a line type and a line weight, and can be hidden or locked. An object can have its **Own colour**.

**Group** makes several objects one to select. **Make block** makes them one thing to place again and again: change the block, and every copy changes.

## Dimensions

**Linear**, **Aligned**, **Angular**, **Radius** and **Diameter** measure what you tap, and follow it when it changes. **Measure** tells you a distance, angle or area without drawing anything.

**Dimension style…** in the menu sets the size of text and arrows. For a drawing at 1:100, set **Scale all sizes ×** to 100. If you use [sheets](sheets.md), you don't need that: they do it for you.

## Text

Text can be in any of the scripts AIO-CAD has fonts for: Latin, Greek and Cyrillic, Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam, Arabic, Hebrew and Thai. **Font** in **Properties** changes the font, and **Add font file…** takes one of your own into the document.

## Drawings in drawings

**Picture** places a photo or scan, and asks for a length you know so that it is true to scale. **Linked drawing** shows another file inside this one. **Update** reads it again.
