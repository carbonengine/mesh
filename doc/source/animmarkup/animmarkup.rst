AnimMarkup
==========

AnimMarkup is a graphical editor for animation markers: the ``.cam`` files that hold the markers, marker ranges,
curves and blend settings of the animations of a CMF file (see :doc:`../cmf/animationMarkersFormat`, :ref:`animation-markers` and
:ref:`animation-cam-curves`). It shows the markers and curves of one animation at a time on a timeline next to a 3D
preview of the animation, so that they can be placed on the frames where things happen, such as the frames where a
foot touches the ground.

AnimMarkup is built with the other tools (``-DBUILD_TOOLS=ON``). Start it without arguments for a new file, or pass a
``.cam`` file to open it:

.. code-block:: bash

   AnimMarkup characters/soldier.cam

Window Layout
-------------

.. code-block:: text

   +------------------ Menu bar (File / Edit / View / Settings) ----------------+
   | File              |                                  | Properties          |
   |  CMF file         |           3D preview             |  (selected marker,  |
   |  animations       |                                  |   range or track)   |
   |  blending         |                                  |                     |
   |  preview meshes   |                                  |                     |
   +-------------------+----------------------------------+---------------------+
   | |< < Play > >|  Loop  Speed   0.42 s / 1.20 s     Add Marker Add Range Fit |
   | Tracks of Walk    | 0.0     0.2     0.4|    0.6     0.8     1.0           |
   | = v Feet   +~ x   |   * Step           |    * Step                        |
   |     Dust       x  | 1      o-----------|--o                               |
   |     0.420         | 0  o--/            |    \-------o-----------------    |
   | = Combo    +~ x   |        [=====|=====Window=====]                         |
   | + Add Track       |                    |                                  |
   +-----------------------------------------------------------------------------+
   | Status bar                                                                  |
   +-----------------------------------------------------------------------------+

The bars between the panels can be dragged to resize them, and the bar at the right end of the **Tracks** header
resizes the track names. Panel sizes, the UI scale and recent files are stored in the user settings
(``%APPDATA%/AnimMarkup/settings.json`` on Windows, ``~/Library/Application Support/AnimMarkup/settings.json`` on
macOS).

Files
-----

AnimMarkup edits ``.cam`` files directly. **File > New** starts an untitled file without animations. A file names one
CMF file and holds the markers of any of its animations, for example all the animations of a character; set the CMF
file in the **File** panel before saving. The CMF file is an asset reference, like the references of animation
networks: when it is in the directory of a path prefix, it is stored with the prefix (see `Path Prefixes`_).

Saving stores the animations sorted by name, markers sorted by time, ranges sorted by begin time and curves sorted by
name within each track; markers at the same time keep their order. Curves without keys are not saved. Opening and saving a file keeps the metadata entries that AnimMarkup doesn't
use.

Unsaved changes are marked with ``*`` in the title, and AnimMarkup asks to save them before it closes or opens another
file.

Animations
----------

The **Animations** list of the **File** panel shows the animations that have markers in the file. Click one to edit
its markers: the timeline, the preview and the playback bar follow the selected animation, and the header of the
timeline names it. Opening a file selects its first animation. Switching animations clears the selection and is not
an edit.

* **Add Animation...** lists the animations of the CMF file that have no markers yet; picking one adds it and selects
  it, **(all)** adds all of them.
* **Change Animation...** moves the markers of the selected animation to another animation of the CMF file, for example
  to reuse markers for a similar animation. Markers and ranges after the end of the new animation are kept, and drawn
  in red, because networks play them at the end of the animation.
* **Remove** removes the selected animation with all its tracks.

Animations that the CMF file doesn't have are shown in red; networks play the rest pose for them. Networks play the
animations of the CMF file without markers in the file as if the CMF file was referenced directly. Adding, changing and
removing animations can be undone like other edits. Dropping a ``.cam`` file on the window opens it. Dropping a ``.cmf`` file sets the CMF file of an untitled
file, or adds a preview mesh otherwise.

Blending
--------

The **Blending** section of the **File** panel sets how the selected animation fades in and out when an animation
network plays it as a runtime animation (see :ref:`animation-runtime-blend-settings`). The code that plays the
animation can override them; these are the defaults of the animation.

* **Blend In** is the time over which the animation fades in, and the **Curve** of the fade: **Linear** changes the
  weight at a constant rate, **Ease In Out** starts and ends the change slowly.
* **Blend Out** is the time over which the animation fades out before its end when it is played once, and when it is
  stopped, with its curve.

A time of 0 doesn't blend; this is the default. When the two times add up to more than the length of the animation,
the panel warns that networks scale them down to fit when the animation is played once. Changing the blend settings
can be undone like other edits; copying and pasting markers doesn't copy them.

Preview
-------

The preview plays the animation at the time of the playhead. The animation is played on the preview meshes, which are
drawn together with the same pose; a character can be made of several files, for example a body and a head saved
separately. Without preview meshes, the preview shows the CMF file of the animation, including any meshes it
contains; if it has none, the bones are drawn. **Show skeleton** draws the bones on top of the meshes.

The skeleton of the CMF file of the animation is bound to the preview meshes by bone names. When that file has no
skeleton, the first skeleton of the preview meshes is used. Animated morph targets are applied to the morph targets of
the preview meshes with the same names.

Edit the preview meshes in the **File** panel: **Add Mesh...** adds files, **Browse** replaces one and **Remove**
removes one. The preview meshes are stored in the file, in the ``previewMeshes`` metadata entry, as a JSON array of
asset references:

.. code-block:: json

   ["res:/characters/soldier.cmf", "res:/characters/soldier_head.cmf"]

When a file has a ``previewMeshes`` entry that is not a JSON array of strings, AnimMarkup reports it when the file is
opened and saves the entry back unchanged until the preview meshes are edited.

In the preview, dragging with the left mouse button orbits the camera, the right button pans, the wheel or the middle
button zooms and **F** frames the models.

Playback
--------

The playback bar above the timeline has these controls:

* **|<** and **>|** go to the start and the end of the animation (**Home** and **End**).
* **<** and **>** go to the previous and next marker, range begin or range end of any track (**[** and **]**).
* **Play** and **Pause** start and stop playback (**Space**). With **Loop**, playback starts over at the end;
  otherwise it stops there.
* **Speed** plays the animation from 0.1 to 2 times as fast.

While the animation plays, each marker flashes as the playhead passes it.

Timeline
--------

The scrubber at the top of the timeline is the time ruler of the lanes below it: they share one time axis, so a time
lines up across the scrubber and all lanes. Click or drag in the scrubber to move the playhead. Times are in seconds.
The times before the start and after the end of the animation are shaded.

* **Ctrl+wheel** zooms around the mouse.
* The wheel over the scrubber, **Shift+wheel** over the lanes or dragging with the middle mouse button pans.
* The wheel over the lanes scrolls through the tracks; the scrubber and the track names stay in place.
* **Fit** (or **View > Fit Timeline**) shows the whole animation.

Every track has a lane. Markers are drawn as diamonds at the top of the lane, with their names next to them when
there is room, and ranges as bars below them. Ranges that overlap are drawn in separate rows, so the lane grows with
them. Below them, each curve of the track has a lane of its own (see `Curves`_). Hovering a marker, range or key shows
its name, times, track and arguments or value.

Tracks
^^^^^^

Each lane starts with the header of its track:

* Drag the handle on the left to move the track; track order is stored in the file.
* The arrow next to the name of a track with curves shows or hides the lanes of its curves.
* Click the name to select the track, double-click it to rename the track.
* **+~** adds a curve to the track.
* **x** deletes the track with its markers, ranges and curves.

**+ Add Track** below the lanes adds a track after the selected one, as does **Edit > Add Track**. The **Properties**
panel of a selected track also renames, moves and deletes it.

Markers and Ranges
^^^^^^^^^^^^^^^^^^

Adding:

Tracks, markers and ranges belong to the selected animation; without one, add an animation first.

* Double-click a lane to add a marker there.
* **Ctrl+drag** in a lane to add a range over the dragged times.
* **Add Marker** (**M**) and **Add Range** add a marker or a range at the playhead to the selected track.

A new marker takes the name of the selected marker, so that a series of markers, such as footsteps, gets the same
name.

Selecting:

* Click a marker or range to select it; **Ctrl+click** adds it to the selection or removes it.
* Drag over an empty part of the lanes to select the markers and ranges in the box, across tracks; **Ctrl** adds them
  to the selection.
* Click an empty part of a lane to select its track. **Ctrl+A** selects everything, **Escape** clears the selection.
* Double-click a marker or range to move the playhead to it.

Changing:

* Drag selected markers and ranges to move them together. Drag the begin or end of a range to change it.
* **Left** and **Right** move the selection by one grid step, or the playhead when nothing is selected.
* **Delete** deletes the selection; **Ctrl+X**, **Ctrl+C** and **Ctrl+V** cut, copy and paste it. Pasted markers
  and ranges start at the playhead in the selected track, and keep their distances and their tracks relative to each
  other. They can be pasted into another animation, for example to copy footsteps between similar animations.

Dragged times snap to the playhead, the start and end of the animation and the other markers and range ends when they
are close, and otherwise to the grid lines of the timeline, which get finer as you zoom in. Hold **Shift** while
dragging to place times freely.

The **Properties** panel edits the selected marker or range: its name, time (or begin and end), string argument and
number argument. The arrow next to the name and string argument fields lists the names and arguments already used in
the file, in all animations. Times after the end of the animation are reported there.

All edits can be undone with **Ctrl+Z** and redone with **Ctrl+Y** or **Ctrl+Shift+Z**. Dragging, and changing a
value by dragging it in the **Properties** panel, is a single step.

Curves
^^^^^^

A curve is a value that changes over the animation, for example the amount of dust a footstep raises. Animation
networks blend the curves of the CAM file with the pose, as scalar curves of type ``Other``, and games read their
values (see :ref:`animation-cam-curves`). Curve names are unique in the animation, across its tracks.

* **+~** in the header of a track, or **Add Curve** in the **Properties** panel of a track, adds a curve to the track.
* Click the name of a curve to select it, double-click it to rename it, and **x** deletes the curve. Below the name, the
  header shows the value of the curve at the playhead.
* A curve named like an ``Other`` curve of the CMF animation is marked with **(!)**: networks use the curve of the CAM
  file instead of that one.

The lane of a curve draws the curve over time, with its keys as dots. The lane shows the values from the lowest to
the highest key, unless the **Properties** panel of the curve sets the values it shows: clear **Fit the keys** and set
the minimum and maximum. These settings are not saved.

* Double-click a curve lane to add a key at that time and value. **Add Key at Playhead** in the **Properties** panel
  adds a key with the current value of the curve.
* Click a key to select it; **Ctrl+click**, box selection and **Ctrl+A** select keys like markers. Clicking an empty
  part of a curve lane selects the curve.
* Drag keys to change their times and values. Times snap like the times of markers, also to the keys of other curves;
  hold **Shift** to move a key only along its time or only along its value, whichever the mouse moved more, without
  snapping. Dragging a key past another key of the curve is allowed; when the drag ends, the keys are sorted, and a key
  dropped on the time of another key replaces it.
* **Delete**, **Ctrl+X**, **Ctrl+C** and **Ctrl+V** work for keys too. Keys copied from one curve are pasted into the
  selected curve; otherwise they go to the curves with the names they were copied from in the track they are pasted
  into.

Between keys, a **Linear** curve changes linearly and a **Step** curve keeps the value of the earlier key; choose the
interpolation in the **Properties** panel of the curve. Before its first key and after its last, a curve keeps the value
of that key. The **Properties** panel of a selected key edits its time and value; keys after the end of the animation
are drawn in red and only change the curve before the end.

Path Prefixes
-------------

References to files are file paths unless they start with a path prefix, such as ``res:/characters/soldier.cmf``.
Prefixes are set in **Settings > Path Prefixes** and are shared with CanEdit (see :doc:`../canedit/canedit`).
**File > Reload Assets** reads the CMF files again, for example after they were exported again.
