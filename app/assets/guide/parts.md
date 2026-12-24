# Parts

In **Part** mode you build a solid step by step. Every step stays in the list and can be changed later.

## From a sketch to a solid

1. **Sketch**: tap a flat face first, or choose a plane.
2. Draw a closed outline with the [drawing tools](drawing.md), and give it [sizes that hold](constraints.md). Then **Finish**.
3. **Extrude** pulls it straight, **Revolve** turns it about an axis, **Sweep** takes it along a path, and **Loft** joins two or more outlines.

**Result** says what happens to the solid that is there: **Add**, **Cut**, **Keep what is common**, or **New body**. Pull the arrow in the view to change a length, or type it.

**Project** takes an edge of the part into the sketch. It follows when the part changes.

## Changing the solid

Tap edges or faces, then choose:

- **Fillet** and **Chamfer** round and bevel edges.
- **Shell** hollows the part out, open at the faces you tapped.
- **Draft** slants faces, so that a part comes out of its mould.
- **Hole** drills at the points of a sketch: plain, for a screw, or threaded, with **Counterbore** or **Countersink**.
- **Pattern** repeats a step or a body **In rows** or **Around an axis**. **Mirror** mirrors one.
- **Combine** joins two bodies, or takes one away from the other.

**Select several** keeps adding to what is selected. A long press lists everything under your finger, also what lies behind.

## The list of steps

**Objects** lists the steps in their order. Open one to change it, or drag it up or down. Its menu can suppress it: the part is then built without it. The bar in the list goes back in time: drag it up, and what comes after waits.

A step that can't be done is marked, and says why. The part shows without it, and nothing is lost.

## Looking and measuring

Tap an edge or face to read its size. Select two for the distance between them. **Cut open** shows the inside. With a **Material** in **Properties**, the part has a mass.

## Parts from other programs

**Import a 3D file…** reads STEP, IGES, STL and OBJ. STEP and IGES become solids that you can cut and drill. STL and OBJ are only surfaces made of triangles: you can place, measure and export them.
