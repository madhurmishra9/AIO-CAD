# M6b demo: a two-storey house

What you can check by hand at the end of M6b. It takes about 25 minutes on your Android phone, or on a desktop. CI builds the same house in `app/integration_test/building_flow_test.dart` on every platform, with exact taps.

## A. The house

1. **Get the APK.** Take `app-arm64-v8a-release.apk` from the `aio-cad-android-apks` artifact of the latest green *CI* run on branch `claude/gifted-galileo-iel9lu`, or build it (`CLAUDE.md`, *Build commands*). Install it over the M6 build. Files saved by M6b don't open in older builds.
2. **A plan to trace.** Photograph a floor plan, or a sketch on paper, as straight from above as you can. New drawing → **Plan** → tool **Picture**. Choose the photo and tap two corners.
3. **Make it true to scale.** The app asks for it next: tap both ends of something whose length you know, and type the length.
4. **Trace it** with **Wall**, **Door** and **Window**. Then select the picture and lower its opacity, or lock its layer.
5. **Stairs.** Tool **Stairs**, kind **U**. Tap where they start, then the way up. The number of steps comes from the storey height. If they are too steep, the properties say so.
6. **A roof.** Tool **Roof**, kind **Hip**, then Enter: it covers all walls.
7. **The next floor.** Open **Floors** → **Copy up…**. Leave **Move the roof up to the new floor** on. You are now on the new floor, with the old one faintly below it. The stairs have their opening.
8. **Change the new floor:** delete a wall, add a balcony with **Slab**.
9. **In 3D.** **Show 3D**, then **Walk**: go to the stairs and up them.
10. **Look inside.** Hide the layer the roof is on. It goes in 3D as well.
11. **Taller rooms.** In **Floors**, set the ground floor's height to `3.5 m`. The stairs get more steps, and everything above moves up.

## B. On paper and in other programs

1. **Both floors on one sheet.** **New drawing sheet…**, then add a **Drawing view** and choose the other **Floor** in its properties.
2. **PDF** of the sheet. The traced picture prints too, unless its layer is hidden.
3. **DXF.** The upper floor is a block beside the ground floor.

## C. Linked drawings (best on a desktop)

1. In a new drawing, tool **Linked drawing**: choose the house. Enter places it at the same coordinates.
2. Change the house in its own tab and save it. Back in the first drawing, select the link and press **Update**.

## What M6b doesn't do yet

- No curved or spiral stairs, railings, dormers or curved walls (G44).
- Phones leave pictures out of DXF files, because the picture has to be a file beside the drawing (G42).
- A linked file shows its ground floor only (G43).

## Tell me

- A3 and A4: was tracing a photo with your thumb workable?
- A9: could you walk up the stairs with the joysticks?
- Do the furniture and the roof look right to you?
