CanEdit
=======

CanEdit is a graphical editor for animation networks (see :doc:`../cmf/animationNetwork`). It shows the network as a
graph of nodes, previews the result on a skinned model and lets you change the control parameters of the network while
it plays.

CanEdit saves networks as documents (``.cane`` files, see `Documents and Export`_) and exports them as ``.can`` files,
which the runtime loads.

CanEdit is built with the other tools (``-DBUILD_TOOLS=ON``). Start it without arguments for a new network, or pass a
``.cane`` document to open it:

.. code-block:: bash

   CanEdit characters/soldier.cane

Window Layout
-------------

.. code-block:: text

   +------------ Menu bar (File / Edit / View / Settings) -----------+
   | Nodes      |  Root > Subgraph                 | 3D preview      |
   | (palette)  |                                  |                 |
   |------------|  Graph                           |-----------------|
   | Properties |                                  | Parameters      |
   |            |                                  |-----------------|
   |            |                                  | Problems and    |
   |            |                                  | assets          |
   +------------+----------------------------------+-----------------+
   | Time line: play / pause, step, restart, speed, time             |
   +-----------------------------------------------------------------+

The bars between the panels can be dragged to resize them. Panel sizes, the UI scale and recent files are stored in
the user settings (``%APPDATA%/CanEdit/settings.json`` on Windows,
``~/Library/Application Support/CanEdit/settings.json`` on macOS). Path prefixes are stored separately, because they
are shared with AnimMarkup (see `Path Prefixes`_).

Editing Networks
----------------

Adding nodes
   Click a node type in the **Nodes** panel to add it in the middle of the graph view, or drag it onto the graph.
   Right-click empty space for the same list. Node types that the open graph can't hold are disabled: the root graph
   and the graphs of states have a single Output node and no SubgraphInput nodes.

Connecting sockets
   Drag from an output socket to an input socket, or the other way around. Sockets and edges are colored by the type
   of data they carry: poses are orange, values green and bone weights blue. Connecting to an input that already has
   an edge replaces it. Dragging a connected input picks up its edge so that it can be moved or dropped. Dropping an
   edge on empty space opens the list of node types that fit the socket; the chosen node is added and connected.

Unconnected nodes
   Nodes that don't contribute to the Output node are drawn faded, together with their edges. They stay in the
   document, but are not exported, and their problems are not reported, so adding a node doesn't make a working
   network invalid. A node counts as soon as it is connected, directly or through other nodes, to the Output node
   of the graph, or of a subgraph or state of a node that counts.

Selecting and moving
   Click a node to select it, Ctrl+click or Shift+click to add or remove it from the selection, and drag on empty space
   to select the nodes in a rectangle. Drag selected nodes to move them. Click an edge to select it.

Properties
   The **Properties** panel edits the selected node: its name, its settings (for example the animation of an
   AnimationSample node or the text of an Expression node) and the constants of value inputs that have no edge.
   Boolean inputs such as ``loop`` are shown as checkboxes and Integer inputs such as ``selector`` as whole numbers.
   Expressions can use the built-in ``networkTime`` variable without an input; the preview restarts it from 0 whenever
   it rebuilds the network after an edit. When the expression or its inputs are invalid, for example an expression that
   uses an input that isn't listed yet, the panel shows the error and keeps the typed text without applying it. Edit
   either field to fix it, and both are applied once they are valid; **Revert** discards the text instead.
   With no node selected, it edits the skeleton of the network and the preview meshes. A network doesn't need a
   skeleton: leave it empty for a network that only animates scalar curves, for example a facial network.

Bone and curve weights
   A BoneWeights node lists weights of bones and, under **Curves**, weights of scalar curves (blend shapes and other
   curves, see :doc:`../cmf/animationNetwork`), each with a default weight for the ones not listed. A curve weight
   applies to the blend shape and the other curve with its name. A NamedBoneWeights node picks a bone mask of the
   skeleton and has one **Curve weight** for all scalar curves, because bone masks only weight bones. The curve names
   to pick from are the ones the animations of the network animate, tagged with their types; they are known once the
   preview has built the network.

Subgraphs
   Double-click a Subgraph node, or select it and press Enter, to open its graph. The bar above the graph shows the
   path from the root graph; click an entry, or press Backspace, to go back. SubgraphInput and Output nodes in a
   subgraph define the sockets of the Subgraph node.

State machines
   Double-click a StateMachine node, or select it and press Enter, to open the state machine view: states are drawn as
   boxes and transitions as arrows. See `Editing State Machines`_.

1D and 2D blends
   Double-click a Blend1D, Blend2D, AdditiveBlend1D or AdditiveBlend2D node, or select it and press Enter, to open its
   view with the axis or plane of its animations and a table of them. See `Editing 1D Blends`_, `Editing 2D Blends`_
   and `Editing Additive Blends`_.

Parameters
   The **Parameters** panel lists the control parameters of the network. Add a parameter by typing its name and
   pressing Add, and drag a parameter onto the graph to create a Parameter node for it. The ``...`` button edits its
   default value and range, or removes it. Parameters used by Parameter nodes can't be removed.

Signals
   The **Signals** panel, below the **Parameters** panel, lists the signals of the network (see `Editing Signals`_).

Undo
   Every change can be undone and redone. Dragging nodes or changing a value counts as one step.

Copy and paste
   Copied nodes are put on the system clipboard as text, together with the edges between them, the contents of
   subgraphs and the definitions of the parameters they use. They can be pasted into another graph, another network
   or another running editor. Parameters that don't exist in the target network are added.

Editing State Machines
^^^^^^^^^^^^^^^^^^^^^^

A StateMachine node plays one of its states at a time and switches between them along transitions (see
:doc:`../cmf/animationNetwork` for how they behave). The state machine view, opened from the node, shows its states
and transitions:

* Right-click empty space and choose **Add State** to add a state. A new state has an Output node, waiting for the
  pose of the state to be connected.
* Double-click a state, or select it and press Enter, to open its graph and edit it like any other graph. The bar
  above the graph shows the state machine and the state; Backspace goes back to the state machine view.
* Drag from the edge of a state onto another state to add a transition; the mouse cursor changes to a hand on the
  edge. A transition from a state back to itself is added with **Add Transition To** in the context menu of the state.
* Click a state or a transition to select it, and drag states to move them. Delete removes the selected states, with
  their transitions, or the selected transition.

The start state has a green border and an arrow pointing at it; set it with **Set as Start State** in the context menu
of a state or in the **Properties** panel. While the preview plays, the current state is highlighted, and so are the
transitions it takes (see `Active Paths`_).

With a state selected, the **Properties** panel edits its name and lists its transitions. With a transition selected,
it edits the condition: an expression over the parameters, ``stateTime`` and ``networkTime``, the end of the animation of the state,
a timeout, or a signal with an optional guard expression that can also use the arguments of the signal (see
`Editing Signals`_). It also edits the blend duration. Transitions with problems, such as an expression that doesn't parse, are
drawn red and explained in the panel. With nothing selected, the panel edits the node: its name, its start state and
whether it resumes its previous state when it becomes active again.

Copying a StateMachine node copies its states, their graphs and its transitions, together with the parameters its
transition expressions use and the signals of its Signal transitions, with the parameters their actions use. Signals
and parameters that don't exist in the target network are added. States themselves can't be copied.

Editing Signals
^^^^^^^^^^^^^^^

Signals are triggered on the network by the game, for example when the character is hit, and can set parameters and
switch states (see :doc:`../cmf/animationNetwork` for how they behave). The **Signals** panel lists them:

* Add a signal by typing its name and pressing Add.
* Click a signal to select it. The **Properties** panel edits its name, its arguments, up to three comma separated
  names, and its actions. A hint warns when an argument hides a parameter or ``networkTime``.
* **Add Action** adds an action that sets a parameter. Choose the parameter and type the value: a number, or an
  expression over the parameters, ``networkTime`` and the arguments, for example ``strength * 2``. The arrows change
  the order in which the actions run, and **Remove** removes one. Problems, such as an expression that doesn't parse or
  a removed parameter, are shown below the action.
* **Delete Signal**, or Delete with the signal selected, removes it. Transitions with a Signal condition for it keep
  no signal until another one is chosen.
* **Fire** triggers the signal in the preview, with the argument values typed next to it; the values are not saved.
  Signals that only referenced networks declare are listed in gray and can be fired too. Parameters set by the
  actions of a fired signal move their sliders in the **Parameters** panel, also while the preview is paused.

Signals of transitions are chosen in the **Properties** panel of the transition, by setting its condition to
**Signal**.

Editing 1D Blends
^^^^^^^^^^^^^^^^^

A Blend1D node, in the **Blending** category of the palette, blends animations placed along an axis by the value of
its x input, for example walk, jog and run animations by speed (see :doc:`../cmf/animationNetwork` for how it
behaves). Connect a Parameter or Expression node to its x input. The view opened from the node shows:

* A graph of the weight of every animation along the x axis, in the color of the animation: each animation has full
  weight at its position and blends linearly into its neighbors. The x range of the node is the lighter area; outside
  it, the speed is marked if the node extrapolates it.
* A marker below the axis for every animation, with its name above its peak. Click a marker to select the animation and
  drag it to move the animation along the axis; hold Ctrl to snap to the grid. Delete removes the selected
  animation, and Backspace goes back to the graph.
* While the preview plays, a vertical line at the x value the node uses, after smoothing, with the weight of each
  animation that contributes, and the speed factor when the speed is extrapolated. While the smoothed value is still
  moving, a dashed line marks the value of the x input it moves towards, the target.
* Below the graph, a table of the animations: their color, file, animation and position. **Add Animations...**
  adds one animation for each selected file, placed after the existing ones with the same spacing. The first
  animations of a node start at its minimum x, and the x range is set around them; after that the range only changes
  when you edit it.

The **Properties** panel edits the node: the name of the x input, the x range, whether the animations are
synchronized, whether the speed is extrapolated outside the x range, and the smoothing mode and time; a time of 0,
shown as off, disables smoothing. **Grid x** divides the x range into that many cells in the view, and Ctrl snaps
dragged animations to them; 0, shown as auto, keeps a grid that adapts to the zoom and snaps to its lines. Lines too
close to see apart are thinned out. The grid is stored in the document but not exported. Animations at
the same position and an x range whose minimum isn't below its maximum are errors, shown in the panel.

Editing 2D Blends
^^^^^^^^^^^^^^^^^

A Blend2D node, also in the **Blending** category, blends animations placed in a plane by its x and y inputs (see
:doc:`../cmf/animationNetwork`). Its view shows the plane, with both ranges stretched to fill it:

* A point for every animation, in the color of the animation and with its name, and the triangles the node blends in.
  Click a point to select the animation; its triangles are shaded by its weight, which falls from its point to the
  opposite edges. Drag a point to move the animation; hold Ctrl to snap to the grid and Shift to move along one
  axis only. With both, only the moving axis snaps.
* The ranges of the node as the lighter rectangle. Animations can lie outside it; there the speed is marked if the node
  extrapolates it.
* While the preview plays, the point the node uses, after smoothing, as a white dot, with a line and the weight to each
  animation that contributes. While the point still moves, a dashed line leads to a ring at the target, the values of
  the inputs.
* Below the plane, the table of animations, with x and y columns. When a node without animations gets several
  animations at once, the first one goes to the center and the others on a circle around it, starting at the top and
  going clockwise, which suits an idle animation and a set of directions; the ranges are set to [-1, 1]. Later
  animations go to a free place near the center of the ranges.

The **Properties** panel edits synchronization and speed extrapolation, then groups the settings of each axis under
**X axis** and **Y axis**: the name of its input, its range, its grid (like the grid of a Blend1D node), and its
smoothing mode and time. Animations on a line are reported as a warning, because the blend only
changes along the line.

Editing Additive Blends
^^^^^^^^^^^^^^^^^^^^^^^

AdditiveBlend1D and AdditiveBlend2D nodes, also in the **Blending** category, blend additive animations like Blend1D
and Blend2D nodes and add the result to the pose connected to their **pose** input, scaled by their **alpha** input
(see :doc:`../cmf/animationNetwork`). Connect the pose to add to, for example the output of a locomotion blend; the
optional **weights** input limits the additive animations to some bones.

Their views and **Properties** panels are the ones of Blend1D and Blend2D nodes, with an **Additive space** setting:
**Local**, **Model space rotation** or **Model space transform**. In local space, the rotations of the animations turn
each bone around its own axes; in the model space modes, they turn it around the axes of the model whatever its
parents do, and **Model space transform** also moves bones along the axes of the model (see the additive spaces in
:doc:`../cmf/animationNetwork`). AdditiveBlend nodes have the same setting in their **Properties** panel. The table of
animations has two more columns:

* **Base pose**: what the animation is relative to, **Rest pose** or **Animation frame**. Added animations are
  relative to their first frame.
* **Base time**: for **Animation frame**, the time in seconds of the frame used as the base pose. Once the animation
  is loaded, the field is limited to its length. A base time outside the animation is reported as a warning.

Referencing Networks
^^^^^^^^^^^^^^^^^^^^

A NetworkReference node, in the **Structure** category of the palette, plays another network: an exported ``.can``
file, for example a locomotion network shared by several characters (see :doc:`../cmf/animationNetwork` for how
references behave). Select the file in the **Properties** panel with **Browse**, or type its reference. The node gets
one input per control parameter of the referenced network.

An input that is not connected feeds the default value of its parameter. Check **Override** next to the input to use
the constant of the input instead; the **Inputs** section then edits the constant. When the referenced network is
exported again with other parameters, the node keeps its inputs and shows a warning; **Refresh Inputs** matches them
to the new parameters and keeps the connections, constants and overrides of the inputs that still exist.

The network itself can't be edited from the node, because ``.can`` files only contain what the runtime needs. If its
document is next to it, with the same name and the ``.cane`` extension, **Open Source Document** opens it, asking to
save the current document first. After changing and exporting the referenced network, use **File > Reload Assets** to
load it again.

A network can't play itself, also not through other networks: references that form a cycle are errors. The export path
of the document counts as the path of the network, so a referenced network that references the exported file is
reported too.

Runtime Animations
^^^^^^^^^^^^^^^^^^

A RuntimeAnimation node, in the **Poses** category of the palette, plays animations that the game chooses at runtime
over its pose input (see :doc:`../cmf/animationNetwork`). The game finds the node by its name, which the
**Properties** panel edits as **Runtime name**. New nodes get a name no other node of the network has:
``RuntimeAnimation``, ``RuntimeAnimation2`` and so on. A node without a name, or with the name of another
RuntimeAnimation node in any graph of the network, is an error. Pasted nodes keep their names, so rename them after
pasting.

The preview doesn't play runtime animations: it shows the pose input of the node.

Sync Groups
^^^^^^^^^^^

Animations in the same sync group play in step (see :doc:`../cmf/animationNetwork` for how the leader of a group is
chosen). Select an AnimationSample node and type the name of its group under **Sync group** in the **Properties**
panel, or pick one of the groups already used in the document from the drop-down next to it; **<none>** takes the
node out of its group. **Sync role** sets whether the node leads the group: **WeightedLeader** when it has the largest
weight, **Leader** whenever it plays, **Follower** only when nothing else of the group plays. The role can only be
changed while the node is in a group.

**Sync Groups** at the right end of the bar above the graph, or **View > Highlight Sync Groups**, turns on a mode
that shows the groups:

* AnimationSample nodes in a group get the color of their group in the header, the same in every session. Nodes with
  the Leader or Follower role show an **L** or **F** badge.
* Subgraph, StateMachine and NetworkReference nodes, and the states of a state machine, show one dot in the color of
  each group they contain. Nodes that contain no group are faded.
* While the preview plays, the node leading each group gets a thick border in the group color and a crown. The
  Subgraph and StateMachine nodes and states that contain a leader get a gold border and a crown, so the leader can be
  followed from the root graph. Leaders inside referenced networks are not shown.
* A legend in the top right corner of the graph lists the groups with their color and current leader.

Active Paths
^^^^^^^^^^^^

While the preview plays, the graphs show which parts of the network make the pose of the preview.
**View > Highlight Active Paths** turns this on and off; it is on by default and the editor remembers the choice.

* Edges whose pose contributes to the output of the network keep their color but are drawn thicker, with stripes
  in a dark shade of that color moving from the source of the pose towards the output. The more the pose weighs in
  the output, the darker the stripes: an animation blended in at 10% has faint stripes. A pose used several times,
  for example by a node that feeds two inputs, highlights each edge by its own contribution.
* Edges whose pose is computed but doesn't weigh in the output get faint stripes that don't move, for example
  the base input of an AdditiveBlend node, which is subtracted, or input A of a Blend node with bone weights.
* Edges into and out of subgraphs and Output nodes, and the edges inside state graphs, show the pose that passes
  through them. Edges that carry values instead of poses, such as parameters, are never highlighted, and neither are
  the edges inside networks played by NetworkReference nodes.
* In the state machine view, a transition that is blending its states is drawn thicker, with stripes in a dark shade
  of its color that grow from the source state to the target as the blend progresses. When the blend ends, the stripes
  cover the whole transition and fade out over half a second. Transitions without a blend duration show the same
  fading stripes when they are taken, also while the preview is paused and a parameter or signal makes the state
  machine switch.
* A state machine that doesn't contribute to the pose highlights none of its transitions. Seeking on the timeline, or
  restarting, shows the transitions still blending at the new time but no fades for the transitions taken on the way.

Showing the Pose of an Output
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Right-click the output socket of a node that carries a pose and choose **Show Pose** to see that pose in the preview
instead of the output of the network, for example to check one input of a blend. The context menu of a node offers the
same, with a submenu when the node has several pose outputs. The output doesn't need to be connected, so the pose of a
node can be checked before it is wired up.

The shown output gets a blue ring and, next to it, a callout with an eye and a close button; the close button stops
showing the pose. When the view is zoomed far out, only the ring is drawn.

While a pose is shown:

* Nodes and edges that don't contribute to the shown pose are faded, like unconnected nodes. Hovering such a node says
  so; its problems are still reported, because it is still exported. Inside a subgraph or state that contributes, all
  connected nodes contribute.
* A pose inside a state is shown as if the state machine were always in that state: it starts in the state and takes
  no transitions. In its state machine view, the other states and all transitions are faded.
* The bar below the breadcrumb and the line above the preview tell which pose is shown. **Go to** opens the graph of
  the output and selects its node; **Exit**, the close button of the callout or Esc shows the output of the network
  again. Choosing the checked **Show Pose** of the shown output does too.
* The network can be edited as usual, and the preview follows the edits. Active paths, current states and the blend
  space markers show what happens in the shown pose. Playback keeps its time and parameter values when a pose is shown
  or hidden.

The editor stops showing the pose when its node is deleted, or when its output no longer carries a pose. The shown pose isn't saved in the
document and isn't part of the undo history; undo and redo keep it where they can.

Keyboard and Mouse
^^^^^^^^^^^^^^^^^^

.. list-table::
    :header-rows: 1
    :widths: 35 65

    * - Input
      - Action
    * - Mouse wheel
      - Zoom the graph at the mouse position
    * - Middle drag, right drag, Space + drag
      - Pan the graph
    * - Delete
      - Delete the selected nodes or edge, the selected states or transition, or the selected animation of a blend
        node
    * - Ctrl+C, Ctrl+X, Ctrl+V
      - Copy, cut and paste nodes (pasted at the mouse position)
    * - Ctrl+D
      - Duplicate the selected nodes
    * - Ctrl+A
      - Select all nodes of the open graph, or all states of the open state machine
    * - F, Home
      - Frame the selected nodes, frame all nodes
    * - Enter, Backspace
      - Open the selected subgraph, state machine, blend node or state, go back
    * - Ctrl+Z, Ctrl+Y (Ctrl+Shift+Z)
      - Undo, redo
    * - Ctrl+N, Ctrl+O, Ctrl+S, Ctrl+Shift+S
      - New, open, save, save as
    * - Ctrl+E, Ctrl+Shift+E
      - Export, export as
    * - Esc
      - Stop showing the pose of an output (see `Showing the Pose of an Output`_)

**Edit > Auto Arrange** lays out the open graph automatically, or arranges the states of the open state machine in a
grid. It is also applied to nodes without a position when a
document is opened, for example in documents written by other tools.

Preview
-------

The preview plays the network on the preview meshes. A character can be made of several files, for example a body and
a head saved separately: all preview meshes are drawn together with the same pose. When no preview mesh is set, the
preview shows the skeleton file, including any meshes that file contains; if it has none, the bones are always drawn.

Edit the list under **Preview Meshes** in the **Properties** panel with no node selected: **Add Mesh...** adds a file,
and each entry can be edited, browsed for again or removed. Dropping ``.cmf`` files on the window adds them to the list.
Each mesh is bound to the network skeleton by bone names; bones that are not in the network skeleton keep their bind
pose. **Show skeleton** draws the bones on top of the meshes. A mesh that fails to load is reported in the preview and
in the **Problems and Assets** panel, and the other meshes are still shown.

Drag with the left mouse button to orbit, the right button to pan, and use the wheel or the middle button to zoom. F
frames the model.

The preview applies the blend shape weights of the network to the morph targets of the preview meshes: each morph
target takes the weight of the blend shape with the same name. Morph targets that the network doesn't animate, and all
morph targets while the network can't be evaluated, have weight 0. When the network animates blend shapes, the
**Blend Shapes** list under the parameters shows their current weights. Weights aren't clamped: the bars show the range
0 to 1 and the numbers the exact weights. When the network animates other curves (``Other`` animation channels), the
**Other Curves** list shows their current values as numbers; they drive nothing in the preview.

The network is rebuilt shortly after each change. Playback continues at the same time and with the same parameter
values. The sliders in the **Parameters** panel change the parameter values of the preview only; they are not saved.

The time line plays, pauses and steps the network. Networks only play forward, so moving the time back replays the
network from the start. Length sets the range of the time slider.

Animation Markers
-----------------

An AnimationSample node or an animation of a blend space node can play a ``.cam`` file instead of a ``.cmf`` file: a
file that names a ``.cmf`` file and holds the markers and marker ranges of its animations (see
:doc:`../cmf/animationMarkersFormat`). The browse buttons for animations accept both kinds of files. For a ``.cam``
file, the animation list of the **Properties** panel and of the table of a blend space lists the animations of the
``.cmf`` file it names, and marks those that have markers with **(markers)**. An animation without markers plays
without them. CanEdit shows ``.cam`` files; create and edit them with AnimMarkup (see
:doc:`../animmarkup/animmarkup`).

The **Properties** panel of an AnimationSample node that plays a ``.cam`` file shows the **Markers** of its animation
under the settings:
one row per track, markers as ticks and ranges as bars over the length of the animation. Hovering a marker or range
shows its name, times, track and arguments. Markers and ranges past the end of the animation are drawn at its end in
red, because networks clamp them there. The white line is the time of the node in the preview, and the ranges it is
inside are highlighted; the line is gray while the node doesn't contribute to the pose, which is when it reports
nothing.

While the preview plays, the **Marker Events** panel below the **Parameters** panel shows the markers and the range
begins and ends the network reports, with the time of the preview, the arguments and, for
markers, the weight (see :ref:`animation-markers` for when they are reported). The panel appears once the network plays
animations with markers, and the bar above the **Problems and Assets** panel resizes it. The check boxes filter the
kinds of events and **Clear** empties the list. The listed events are also drawn as ticks on the time slider at the
time they were reported, in the color of their kind: yellow for markers, green for range begins and red for range ends.
Hovering a tick shows the events at that time with their arguments. The list follows new events while it is scrolled to the end. Moving the time with the time
line and rebuilding the network after a change replay the network silently, so the list only shows events of playback.

Missing Assets
--------------

A network can be opened and edited while some of the files it references are missing; the problems are listed in
the **Problems and Assets** panel and marked on the nodes.

* Missing animations play the rest pose, missing bone masks weight all bones fully and unknown bones in BoneWeights
  nodes are ignored, so the rest of the network still plays. Missing referenced networks, and referenced networks
  with errors, play the rest pose too.
* If the skeleton the network references is missing, the network can't be evaluated or edited: fix the skeleton
  reference in the **Properties** panel (with no node selected) first, or clear it for a network without a skeleton.
  The preview shows the preview mesh in its rest pose.

**File > Reload Assets** reads all referenced files again, for example after they were exported again.

Path Prefixes
-------------

References to files are file paths by default. A path prefix maps a name to a directory, so that networks can use
references that don't depend on where the content is on a computer: with the prefix ``res`` mapped to
``c:\content``, the reference ``res:/characters/soldier.cmf`` resolves to ``c:\content\characters\soldier.cmf``.

Prefixes are set in **Settings > Path Prefixes**. Prefix names have at least two characters, so that they are not
mistaken for drive letters. Files picked with the Browse buttons are stored with a prefix when they are in the
directory of a prefix.

The prefixes are shared by CanEdit and AnimMarkup (see :doc:`../animmarkup/animmarkup`), and stored in
``%APPDATA%/CarbonMeshTools/pathPrefixes.json`` on Windows and
``~/Library/Application Support/CarbonMeshTools/pathPrefixes.json`` on macOS. When that file doesn't exist yet,
CanEdit creates it with the prefixes earlier versions stored in its own settings.

Embedded Assets
---------------

An embedded asset is a CMF or CAN file whose contents are packed into the exported ``.can`` file. References to its
path then use the embedded copy instead of loading the file, which makes the exported network self-contained at the
cost of a larger file. Only the skeleton and the animations the network uses from a CMF file are exported; meshes and
unused skeletons and animations are left out. A CAN file is exported with all its networks.

An embedded network may reference other ``.can`` files. Those are loaded at runtime unless they are embedded too: the
panel lists them under the embedded files, with an **Embed** button each. Networks that the referenced file embeds
itself are always exported.

**Embed File...** in the **Problems and Assets** panel marks a file as embedded. The document only stores its
reference: the file is read when the document is opened, when **File > Reload Assets** is used and again when the
network is exported, so the exported network always contains the current file. Undo and redo reuse the contents read
before.

An embedded file that can't be read is listed with the error in the panel and the network uses the asset loader for
its path, as if it weren't embedded. A network whose embedded files can't be read is not exported, and neither is a
network that uses a skeleton or animation an embedded file doesn't contain.

Documents and Export
--------------------

**File > Save** writes the document: a UTF-8 JSON file with the ``.cane`` extension that holds the whole network
together with the node positions, the pan and zoom of each graph, the preview meshes and the export path. Documents are
meant to be kept in source control: they are indented, and nodes are stored in a stable order.

**File > Export** (Ctrl+E) writes the network in the CAN format to the export path of the document. The first export
asks for the path, and **Export As...** (Ctrl+Shift+E) always asks. The export path is stored in the document, relative
to the document file, so changing it is a change of the document. Exporting doesn't save the document.

Networks with errors (see the **Problems and Assets** panel) are not exported. Assets that are still loading and
warnings, such as missing external animations, don't prevent the export. Animations missing from embedded files do,
see `Embedded Assets`_.

Exported ``.can`` files can't be opened in CanEdit: they only contain what the runtime needs. Keep the ``.cane``
document and export it again after changes.

Document Format
^^^^^^^^^^^^^^^

An abbreviated document:

.. code-block:: json

    {
        "format": "cane",
        "version": 1,
        "skeleton": { "asset": "res:/characters/soldier.cmf", "name": "" },
        "parameters": [ { "name": "speed", "default": 0.0, "min": 0.0, "max": null } ],
        "metadata": { "owner": "animation-team" },
        "embeddedAssets": [ "res:/characters/soldier_idle.cmf" ],
        "previewMeshes": [ "res:/characters/soldier.cmf", "res:/characters/soldier_head.cmf" ],
        "exportPath": "../export/soldier.can",
        "graph": {
            "view": [ -120.0, -40.0, 1.0 ],
            "nodes": [
                {
                    "type": "Output", "name": "", "position": [ 600.0, 0.0 ], "inputs": [ 0.0 ],
                    "settings": { "socketName": "", "socketType": "Pose" }
                },
                {
                    "type": "AnimationSample", "name": "Idle", "position": [ 300.0, 0.0 ], "inputs": [ 0.0, 1.0, 1.0 ],
                    "settings": { "asset": "res:/characters/soldier_idle.cmf", "animation": "Idle" }
                }
            ],
            "edges": [ [ 1, 0, 0, 0 ] ]
        }
    }

* ``format`` and ``version`` identify the file. CanEdit rejects documents of newer versions.
* ``parameters`` are the control parameters in order. Limits without a value (``null``) are unbounded.
* ``metadata`` holds key-value string pairs that are stored in the Metadata section of exported ``.can`` files (see
  :doc:`../cmf/animationNetworkFormat`). It is optional and left out when empty. CanEdit has no UI for metadata yet;
  edit the document to change it. Entries with an empty key are skipped.
* AnimationSample nodes store their sync group in ``syncGroup`` and their role in ``syncRole`` (``WeightedLeader``,
  ``Leader`` or ``Follower``); both are left out when they have their default value, no group and WeightedLeader.
* ``graph`` is the root graph. ``view`` is the graph position at the top left corner of the view followed by the
  zoom. ``nodes`` lists the nodes with their type, name, position, input constants (one per input; ``null`` for no
  value) and type specific settings; Parameter nodes reference parameters by name. Subgraph nodes contain their graph
  in ``graph``, in the same form. ``edges`` connects ``[ output node, output socket, input node, input socket ]``,
  with nodes referenced by their index in ``nodes``.

Nodes without a position are placed automatically. Parts of a document that can't be applied, for example an edge
between sockets of different types or an unknown node type, are skipped with a warning when the document is opened;
the document is then marked as modified.
