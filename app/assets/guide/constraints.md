# Sizes that hold

A drawing or sketch can know its own rules: this line is level, those circles are equal, this side is 120 long. Change one number, and the rest follows.

## Rules

Select one or more objects. A bar shows the rules that fit them: **Horizontal**, **Vertical**, **Parallel**, **Perpendicular**, **Tangent**, **Equal**, **Concentric**, **Symmetric**, **Coincident**, **Midpoint**, **Fixed**.

For a drawing that is nearly right, **Constrain automatically** finds the rules it almost keeps and offers to add them.

## Sizes

**Distance**, **Angle**, **Radius** and **Diameter** in the same bar add a dimension that holds. Type its number, and the drawing changes.

If the size follows from the others already, there is nothing for it to hold. The app then offers **Only measure**.

## How free it is

A small sign in the view says **DOF** and a number: in how many ways the drawing can still move. Drag something to see how. When nothing can move, it says **Fully constrained**.

If a rule can't be kept together with the others, it is refused, and the message names those in the way. Nothing changes until all of it fits.

## Variables

**Variables**, beside the layers, gives a number a name: `wall` is `2 mm`. Then type `wall`, or `2 * wall + 1`, wherever a number goes: in sizes, in **Properties**, in the steps of a part. Change the variable, and everything that uses it follows.

A variable can use others. It can't use itself, not even by way of others.
