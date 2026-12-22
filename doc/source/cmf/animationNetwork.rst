Animation Networks
==================

An animation network is a graph of nodes that combines skeleton poses into one output pose. Nodes sample
animations, blend and switch between poses and compute blend factors from control parameters. Edges between nodes
show the data flow. A game sets the control parameters, for example the movement speed of a character, and the
network turns them into a pose every frame.

Networks are stored in CAN files (Carbon Animation Network, ``.can``), see :doc:`animationNetworkFormat`.

Overview
--------

The feature consists of three classes:

* ``cmf::AnimationNetworkBuilder`` (``cmf/animationnetworkbuilder.h``) creates and edits networks. It is meant for
  tools: it uses simple, editable data structures, validates the network while it is being edited and saves it as a
  CAN file.
* ``cmf::AnimationNetwork`` (``cmf/animationnetwork.h``) is a read-only network loaded from a CAN file. It reads the
  network directly from the file buffer and loads the CMF files the network references. Games create one network
  per network asset.
* ``cmf::AnimationNetworkInstance`` (``cmf/animationnetworkinstance.h``) evaluates a network for one animated
  object. It holds the playback state, such as the time of every animation, and computes the pose. Games create one
  instance per animated object.
* ``cmf::AnimationNetworkDebugView`` (``cmf/animationnetworkdebugview.h``) inspects the playback state of an
  instance, for example to show it in an editor. Get one with ``AnimationNetworkInstance::GetDebugView``.

.. code-block:: text

    Tool:   AnimationNetworkBuilder --Save()--> .can file
    Game:   .can file --Load()--> AnimationNetwork --> AnimationNetworkInstance (one per object)

Concepts
--------

Graphs, Nodes and Sockets
^^^^^^^^^^^^^^^^^^^^^^^^^

A network has a root graph. A graph contains nodes and edges. Each node has input and output sockets; an edge
connects an output socket of one node to an input socket of another node. Sockets have one of three types, and
edges can only connect sockets of the same type:

* **Pose**: one local transform per skeleton bone and one value per scalar curve (see `Scalar Curves`_).
* **BoneWeights**: one weight per skeleton bone and per scalar curve, used to restrict blends to parts of the
  skeleton and to some scalar curves.
* **Float**: a single number, used for blend factors, speeds, selectors and so on.

Graphs must be acyclic. The root graph has an Output node whose input is the result of the network.

Inputs that are not connected behave as follows:

* Pose inputs must be connected; a network with an unconnected pose input can't be evaluated.
* Float inputs use a constant value stored in the node. Every node type has sensible defaults, for example a speed
  of 1. Editors show some Float inputs differently: ``loop`` as a Boolean and ``selector`` as an Integer (see
  `Value Kinds`_).
* BoneWeights inputs are optional; without them, a blend applies to all bones in the same way.

Only nodes connected to the result count. A node is **used** if it is the Output node of the root graph, the Output
node of a state of a used StateMachine node, a SubgraphInput or Output node in the graph of a used Subgraph node, or
if one of its outputs is connected to a used node. ``AnimationNetworkBuilder`` saves only used nodes and doesn't
report problems of the others. Nodes that are still being wired up don't stop the rest of the network from being
saved and evaluated.

Control Parameters
^^^^^^^^^^^^^^^^^^

A network defines named control parameters, each with a default value and a range. Parameter nodes output the
current value of a parameter, and several Parameter nodes may output the same parameter. Instances clamp the values
they are given to the parameter range.

Expressions
^^^^^^^^^^^

Expression nodes compute a Float from Float inputs with an expression such as ``min( speed / 4, 1 )``. Every input
name of the expression becomes an input socket of the node. Expressions are parsed by the
`carbonengine parser <https://github.com/carbonengine/parser>`_ library. They support arithmetic, comparisons,
logical operators, the ternary operator and functions such as ``min``, ``max``, ``abs``, ``sqrt``, ``sin`` and
``cos``.

Expressions can also use the built-in ``networkTime`` variable, the total time in seconds passed to
``AnimationNetworkInstance::Update`` (the value of ``GetTime``). It needs no input socket, so an expression such as
``0.5 + 0.5 * sin( networkTime * 2 )`` oscillates on its own. An input named ``networkTime`` hides the built-in
variable. The time is a float that keeps growing, so after many hours of play its precision drops to milliseconds;
expressions that need smooth periodic motion over long sessions should take the time from a parameter instead.
Versions of the library from before ``networkTime`` was added report expressions that use it as invalid when the
network is loaded.

Subgraphs
^^^^^^^^^

A Subgraph node contains a graph of its own. SubgraphInput nodes inside the graph define the input sockets of the
Subgraph node, and Output nodes define its output sockets. Each of them declares the name and type of its socket.
Subgraphs group parts of a network; they use the skeleton and control parameters of the network and have no
runtime cost, because they are inlined when the network is prepared for evaluation.

State Machines
^^^^^^^^^^^^^^

A StateMachine node plays one of its states at a time. Each state is a graph of its own, like the root graph: it has
one Pose Output node and no SubgraphInput nodes, and it reads values through Parameter nodes. Directed transitions
connect the states, and the output of the node is the pose of the current state.

One state is the start state. The machine enters it the first time the node contributes to the pose. When the node
contributes to the pose again after it didn't (for example after the alpha of a Blend above it was 0), it restarts
from the start state, or, with **resume on activate**, continues in the state it was in.

Each transition has a condition. Every time the network is updated, the conditions of the transitions leaving the
current state are checked, and the first one that holds is taken; at most one transition is taken per update.
The conditions are:

* **Expression**: an expression like the ones of Expression nodes, true when it is not 0. It uses the control
  parameters by name, ``stateTime``, the time in seconds spent in the current state, and ``networkTime`` (see
  `Expressions`_), for example ``speed > 2 || stateTime > 5``. A parameter named ``stateTime`` or ``networkTime``
  hides the built-in variable.
* **Animation finished**: true when the animation of the current state reaches its end. Only states whose Output node
  is connected directly to an AnimationSample node (possibly through subgraphs) with an unconnected ``loop`` input of
  0 and an unconnected ``time`` input finish; other nodes may drive its ``speed``. States connected directly to a
  Blend1D or Blend2D node with an unconnected ``loop`` input of 0 finish too, see `1D Blends`_. All other states, for example
  looping or blended animations and AdditiveBlend1D or AdditiveBlend2D nodes, never finish.
* **Timeout**: true when the machine has spent the timeout in the current state.
* **Signal**: true in the update after a signal of the network was triggered (see `Signals`_), if its optional
  guard expression holds. The guard is an expression like the ones of the Expression condition that can also use the
  arguments of the signal by name, for example ``strength > 0.5``; an argument hides a parameter or built-in variable
  with the same name. If the signal was triggered several times since the last update, the transition is taken if the
  guard holds for any of them. A signal that arrives while the node doesn't contribute to the pose, or while the
  machine is in another state, is lost.

Entering a state restarts the playheads of all AnimationSample nodes and blend space nodes (Blend1D, Blend2D,
AdditiveBlend1D and AdditiveBlend2D) in its graph, including
nested subgraphs and state machines, so that the state plays its animations from the start.

A transition with a duration blends from the previous pose to the new state over that time: the new state fades in
on top of the pose so far. If another transition is taken while a state is still fading in, the new state fades in
on top of that blend, so several states can fade out at the same time. A state that is fully faded in hides the ones
below it, which then stop being evaluated. At most eight states are blended; the oldest one is dropped if a ninth
transition starts.

Signals
^^^^^^^

Signals let the game tell a network that something happened, for example that the character was hit. The network
declares the signals it reacts to, each with a name and up to three float arguments, also named, which carry
whatever the game wants to pass along, for example the direction and strength of a hit. A signal reacts in two ways:

* Its **actions**, which run in order when it is triggered. The only action is **Set parameter**: it sets a control
  parameter to the value of an expression over the parameters, ``networkTime`` and the arguments of the signal, for
  example ``strength * 2``, clamped to the range of the parameter. A number sets a constant value.
* Transitions with a **Signal** condition (see `State Machines`_).

Triggered signals are handled at the next update: first the parameter values set with ``SetParameter`` are applied,
then the actions of the signals run in the order the signals were triggered, so a value set by an action wins over
one set with ``SetParameter`` in the same update, and then the transitions are checked. Signals the network doesn't
declare are ignored.

Referenced networks (see `Network References`_) receive the signals of the network that plays them, by name, and
react to them with their own actions and transitions. An action of a referenced network that sets a parameter fed by
a NetworkReference input overrides the input for that update only; the input sets the parameter again in the next one.

Network References
^^^^^^^^^^^^^^^^^^

A NetworkReference node plays another network: the root graph of a CAN file. This lets several networks share a
part, for example a locomotion network used by many characters, which is authored and exported once. The referenced
network is either an external CAN file, loaded through the asset loader when the network loads, or a network embedded
in the same file (see `Embedding Assets`_). Referenced networks can reference further networks, but references must
not form a cycle.

The node has one Pose output, the output of the referenced network, and one Float input for each control parameter of
the referenced network. The input feeds the parameter of the same name: when it is connected, the parameter takes
the connected value; when it isn't, the parameter keeps its default value, unless the input is **overridden**, in
which case it uses the constant of the input. The node stores the names of its inputs, and they are matched to the
parameters by name when the network loads, so a referenced network can change after the referencing network was
saved: parameters without an input keep their default value, and inputs without a parameter are ignored with a
warning. Values passed to a referenced network are not clamped to the range of its parameters.

The skeleton of the referenced network is ignored: referenced networks are evaluated with the skeleton of the root
network, and their animations are matched to it by bone name like any other animation. A referenced network that
references a different skeleton is reported as a warning. A referenced network without a skeleton, for example one
that only animates facial blend shapes, can be played by a network with any skeleton.

Every NetworkReference node plays its own copy of the network: two nodes that reference the same file have their own
playheads, random choices and state machine states. Like subgraphs, referenced networks have no runtime cost of their
own, because they are inlined when the network is prepared for evaluation. Their control parameters are not
parameters of the root network: ``AnimationNetworkInstance::FindParameter`` only finds the parameters of the root
network, and ``AnimationNetworkDebugView::GetCurrentState`` only the state machines of the root network.

Scalar Curves
^^^^^^^^^^^^^

Besides the bone transforms, a pose holds the values of **scalar curves**: animation channels whose target type is
``cmf::AnimationChannelTargetType::MorphTarget`` or ``cmf::AnimationChannelTargetType::Other``, with a ``target`` name
and a curve with one value per key. Other channels, for example ``Other`` channels with three values per key, are
ignored. There are two kinds of scalar curves:

* **MorphTarget** curves are the weights of blend shapes (also called morph targets).
* **Other** curves are any other values the animations carry, for example a footstep volume or the weight of a
  gameplay effect. The network blends them and the game reads them.

.. _animation-cam-curves:

An animation played with a CAM file (see `Animation Markers`_) also has the curves the CAM file holds for it, as
``Other`` scalar curves (see :doc:`animationMarkersFormat`). A curve of the CAM file replaces an ``Other`` channel of the
animation with the same name; ``MorphTarget`` channels are kept. Other nodes and runtime animations that play the
same animation from the CMF file, without the CAM file, have the channels of the animation.

A scalar curve is identified by its type and its name: a ``MorphTarget`` and an ``Other`` channel with the same
``target`` are different scalar curves. The set of scalar curves isn't declared anywhere: when a network is prepared
for evaluation, it collects the scalar curves of all animations of its nodes, including the nodes of referenced
networks and nodes that don't contribute to the pose at the moment. They are sorted by type, the ``MorphTarget``
curves first, and then by name, so the index of a scalar curve only depends on the set of scalar curves. Runtime
animations can add more scalar curves to an instance (see `Scalar Curves of Runtime Animations`_).

Every node that produces a pose treats the scalar curves like the bone transforms:

* An animation sets the values of the scalar curves it animates. Scalar curves it doesn't animate are 0, and all of
  them are 0 in the rest pose.
* Blend, Blend1D, Blend2D and state machine transitions interpolate the values linearly with the same factors as the
  bones.
* AdditiveBlend nodes add the difference of the values in ``additive`` and ``base`` to the values in ``pose``,
  scaled by alpha: ``pose + alpha * ( additive - base )``. AdditiveBlend1D and AdditiveBlend2D nodes do the same with
  the base pose of each animation; the base frame of an animation has its values, the rest pose has 0.
* Values are never clamped: ``Other`` curves keep the range of their animations, and additive blends can produce
  blend shape weights above 1 or below 0. Clamp the weights when applying them if the renderer needs it.

BoneWeights inputs weight scalar curves too. A BoneWeights node has a list of scalar curve weights by name and a
default weight for the scalar curves it doesn't list, besides its bone weights; a weight applies to the scalar curves
of both types with its name. Skeleton bone masks only weight bones, so a NamedBoneWeights node has one weight for all
scalar curves; it is 0 by default, which keeps the scalar curves of the first pose of a blend. Weights of scalar
curves that no animation of the network animates are ignored.

A network doesn't need a skeleton: a network without one, for example a facial network, has no bones and only
animates scalar curves. Its BoneWeights nodes only weight scalar curves, and its NamedBoneWeights nodes weight all
bones fully, like with a missing mask.

``AnimationNetworkInstance::GetScalarCurveCount``, ``GetScalarCurveName``, ``GetScalarCurveType`` and
``GetScalarCurveValues`` describe the scalar curves of an instance and their values. The ``MorphTarget`` curves are
matched to the morph targets of meshes (``cmf::MorphTarget::name``) by name. Map them when the number of scalar
curves of the instance changes, which only happens when runtime animations add scalar curves, and apply the values
every frame:

.. code-block:: cpp

    // Kept with the instance: the morph target of the mesh for each scalar curve of the instance, NO_MORPH for
    // Other curves and blend shapes the mesh doesn't have
    std::vector<uint32_t> morphIndices;

    // Every frame, after Update and Evaluate
    if( morphIndices.size() != instance.GetScalarCurveCount() )
    {
        // The scalar curves keep their indices, so only the new ones need to be mapped
        for( uint32_t i = static_cast<uint32_t>( morphIndices.size() ); i < instance.GetScalarCurveCount(); ++i )
        {
            const bool blendShape = instance.GetScalarCurveType( i ) == cmf::AnimationChannelTargetType::MorphTarget;
            morphIndices.push_back( blendShape ? FindMorphTarget( mesh, instance.GetScalarCurveName( i ) ) : NO_MORPH );
        }
    }
    if( const float* values = instance.GetScalarCurveValues() )
    {
        for( uint32_t i = 0; i < instance.GetScalarCurveCount(); ++i )
        {
            if( morphIndices[i] != NO_MORPH )
            {
                SetMorphWeight( mesh, morphIndices[i], values[i] );
            }
        }
    }

Find the ``Other`` curves the game uses in the same way, by type and name, and read their values after each
``Evaluate``.

Sync Groups
^^^^^^^^^^^

Animations that are blended together often have to stay in step, for example a walk and a run cycle, which must put
the same foot down at the same time while the character changes speed. AnimationSample nodes with the same **sync
group**, a name of any text, play in the same *phase*: the same fraction of their animation, whatever its length.
A node with an empty sync group plays freely, as described above.

On every update, each group picks a **leader** among its active members, the members that contribute to the pose
with a weight above 0. The leader plays at the speed of its ``speed`` input. Every other member of the group, active
or not, follows: it jumps to the phase of the leader and its own ``speed`` is ignored, so when a 1 second walk leads a
1.5 second run, the run plays one and a half times as fast as normal. Because inactive members follow too, an
animation that fades in starts in step, also when it is in a state that was just entered. A group without active
members doesn't sync, and all its members play at their own speed.

The **sync role** of each node decides which member leads:

* **WeightedLeader** (the default): leads when it has the largest weight among the WeightedLeader members.
* **Leader**: leads whenever it is active, whatever its weight. Several Leaders of a group should not be active at
  the same time; if they are, the one with the largest weight leads.
* **Follower**: never leads while a WeightedLeader or Leader of the group is active. When only Followers are active,
  the one with the largest weight leads.

Ties go to the node that comes first in the network. The weight of a node is the fraction of the pose it contributes:
a Blend passes ``1 - alpha`` of its weight to ``poseA`` and ``alpha`` to ``poseB`` (bone weights are ignored), a
Switch passes all of it to the selected input, a state machine shares it among the states it blends by their fade
progress, and an AdditiveBlend passes its weight to ``pose`` and ``alpha`` times it to ``additive``. The ``base`` of an
AdditiveBlend is subtracted, so it has weight 0 and never leads. AdditiveBlend1D and AdditiveBlend2D nodes pass their
weight to ``pose``, and ``alpha`` times it to their animations by their blend weights. A node used several times adds
up its weights.

Some members sync in a limited way:

* A node whose ``time`` input is connected has no playhead: it can lead, with the phase given by its time input, but
  it never follows.
* A node without an animation or with an animation of length 0 doesn't belong to any group.
* A follower keeps its own ``loop`` input: a looping follower wraps around with the leader, and a non-looping follower
  finishes when the leader finishes a cycle and stays at its end until its state is entered again. Its
  **Animation finished** transitions are taken on the update after it finishes.

Sync groups span the whole instance: nodes in subgraphs, state graphs and referenced networks join the same group by
name, and every NetworkReference node adds the members of its network again.

``GetWarnings`` reports groups that are probably set up by mistake: a group with a single node, a group with only
Followers, and Followers whose ``time`` input is connected.

1D Blends
^^^^^^^^^

A Blend1D node blends several animations by a single value, its ``x`` input, for example walk, jog and run animations
by the speed of a character. Each animation is placed at a position on the x axis. An animation has full weight when
``x`` is at its position, and its weight falls linearly to 0 at the positions of its neighbors, so at most two
animations contribute at a time. Below the first position the first animation has full weight, and above the last
position the last one. For animations at 10, 60 and 110:

.. list-table::
    :header-rows: 1

    * - x
      - Pose
    * - 0 or 10
      - 100% of the first animation
    * - 35
      - 50% of the first and 50% of the second animation
    * - 70
      - 80% of the second and 20% of the third animation
    * - 110 or more
      - 100% of the third animation

The x input is an ordinary Float input; its name, ``x`` by default, is a setting of the node, so that the node shows
what it blends by. The ``loop`` and ``speed`` inputs apply to all animations of the node, like the inputs of
AnimationSample. There is no ``time`` input: the animations always play from their playheads, which advance whether
the animations contribute to the pose or not. Positions must be unique, and missing animations play the rest pose.

The node has these settings:

* **Synchronized**: the animations play in the same phase, like the members of a sync group. The length of a cycle is
  the duration of the contributing animations weighted by their contribution: halfway between a 1 second walk and a
  2 second run, a cycle takes 1.5 seconds, and both animations play through exactly once. The playback speed changes
  smoothly as ``x`` moves. A non-looping synchronized node finishes when the shared phase reaches the end.
  Unsynchronized animations play at their own pace, and a non-looping node finishes when the animation with the
  larger weight reaches its end.
* **Min x** and **max x**: the x range of the node, shown by editors. Values of ``x`` outside the range are not
  clamped.
* **Extrapolate speed**: above max x, the playback speed is multiplied by ``x / maxX``, and below min x by
  ``x / minX``. The factor is never negative, and a bound of 0 doesn't extrapolate on its side. With max x at 100 and
  ``x`` at 200, the last animation plays at full weight and twice its speed. ``cmf::GetBlend1DSpeedScale`` computes
  the factor.
* **Smoothing** and **smoothing time**: how the node follows changes of ``x``. The smoothing time is the time in
  seconds the value takes to cross the whole x range; the default, 0, uses the input as is. **Linear** (the default)
  moves towards the input at a constant speed, the x range divided by the smoothing time, so a smaller change arrives
  sooner. **EaseInOut** follows the input like a critically damped spring that speeds up and slows down smoothly and
  moves at most at that speed. A node that becomes active again, for example when its state is entered, starts at the
  current input value instead of smoothing towards it.

``cmf::GetBlend1DWeights`` returns the weights of the animations at a value of ``x``, for example to show them in an
editor. ``GetErrors`` reports positions that are not unique and an x range whose minimum is not below its maximum;
``GetWarnings`` reports nodes without animations and, with speed extrapolation, animations outside the x range.

2D Blends
^^^^^^^^^

A Blend2D node blends animations placed in a plane by two values, its ``x`` and ``y`` inputs, for example locomotion
animations by forward and sideways speed, or by speed and turn rate. It works like a Blend1D node with a second axis:
the inputs are named by the node, ``loop`` and ``speed`` apply to all animations, and it has the same
**synchronized** and **extrapolate speed** settings, and smoothing settings for each axis.

The node scales the positions of its animations by its ranges (**min x**, **max x**, **min y** and **max y**), so that
both ranges become [0, 1], and splits them into triangles (a Delaunay triangulation). Scaling makes the blend
independent of the units of the axes: a speed in meters per second and an angle in degrees weigh the same, and the
triangles look the same as in an editor that stretches both ranges to fill the view. Because the ranges change the
triangles, they change the weights.

* Inside a triangle, its three corners blend by the barycentric coordinates of the input, so at most three animations
  play at a time and each one has full weight at its position.
* Outside all triangles, the closest point of the triangles is used, so the animations at the boundary keep their
  weight, like the animations at the ends of a Blend1D node.
* When all animations lie on a line, or there are only two, the input is projected on the line and blended like a
  Blend1D node; ``GetWarnings`` reports it. A single animation always has full weight.

With **extrapolate speed**, each axis scales the playback speed like the ``x`` of a Blend1D node, and the two factors
are multiplied. The axes are smoothed independently, each with its own **smoothing** mode and **smoothing time**, the
time its value takes to cross its range, so a fast-changing input can follow closely while the other one eases. When
the times differ, the point doesn't move along a straight line.

``cmf::GetBlend2DWeights`` returns the weights of the animations at a point, and ``cmf::GetBlend2DTriangles`` the
triangles, for example to draw them in an editor. ``GetErrors`` reports positions that are not unique and ranges
whose minimum is not below their maximum.

Additive Blends
^^^^^^^^^^^^^^^

AdditiveBlend1D and AdditiveBlend2D nodes blend additive animations, for example leaning or aiming offsets, and add
the result to a pose. They have the inputs and settings of Blend1D and Blend2D nodes, followed by a ``pose`` input with
the pose to add to, an ``alpha`` input (default 1) and an optional ``weights`` input. Like all pose inputs, ``pose``
must be connected.

Each animation of the node has a **base pose** that it is relative to:

* **Rest pose**: the rest pose of the skeleton.
* **Animation frame** (the default): the frame of the animation itself at its **base time**, in seconds. Base times
  outside the animation use its closest frame, and ``GetWarnings`` reports them. The base time must be finite.

What an animation adds is its difference to its base pose: an animation that stands still at its base frame adds
nothing. The node computes the difference of each contributing animation, blends the differences with the weights of
a Blend1D or Blend2D node, scales the blended difference by ``alpha`` (clamped to [0, 1]) and, if ``weights`` is
connected, by the weight of each bone, and applies it on top of ``pose``, like an AdditiveBlend node. For animations
at 0 and 1 and ``x`` at 0.5, the node adds half of each difference.

* At ``alpha`` 0 the node passes ``pose`` through and doesn't sample its animations; their playheads keep advancing,
  so that they continue in place when ``alpha`` rises again.
* Missing animations add nothing, and a node without animations passes ``pose`` through.
* The base poses are sampled once, when the network is prepared, and shared by all instances.
* The node finishes an animation cycle when ``pose`` does, like an AdditiveBlend node, so a state whose Output node
  is connected to it never finishes by **Animation finished**.

Additive Spaces
^^^^^^^^^^^^^^^

AdditiveBlend, AdditiveBlend1D and AdditiveBlend2D nodes have an **additive space**, ``cmf::AnimationAdditiveSpace``,
that sets where differences are computed and applied:

* **Local** (the default): the difference of each bone is computed from its local transforms and applied to its local
  transform in ``pose``. A rotation turns the bone around its own axes, which follow its parents: added to a pose
  whose spine is bent, a head nod turns with the spine.
* **ModelRotation**: rotation differences are computed and applied in model space, the space of the whole skeleton.
  The model space transform of a bone is its local transform composed with the transforms of all its parents. A
  rotation turns the bone around the axes of the model whatever its parents do: added to a pose whose spine is bent, a
  nod still turns the head around the model's axis. Translation differences are added to the local position of the
  bone, and scales are multiplied, like in local space.
* **ModelTransform**: rotation and translation differences are computed and applied in model space: an animation that
  moves a bone one unit along the x axis of the model moves it along that axis in the result, whatever the rotations
  of its parents. Scales stay local.

In the model space modes, each bone gets the local transform that gives it its new model space rotation (and position)
under its parent in the result, so bones whose model space rotation the additive animation doesn't change keep the one
they have in ``pose``, even when their parents turn. ``alpha`` scales the model space differences. Bone weights blend
each bone between its local transform in ``pose`` and the result: a bone with weight 0 keeps its local transform and
follows its parent, and a bone with weight 1 gets its model space result whatever the weight of its parent. Scalar
curves are added the same way in all spaces. Networks without a skeleton always blend in local space.

Model space differences cost more than local ones: the node converts its inputs to model space every time it is
evaluated. Rotations and scales are composed separately, which is exact when parent scales are uniform.

.. _animation-markers:

Animation Markers
^^^^^^^^^^^^^^^^^

An animation can be played with **markers**: named points in time, for example footsteps, and **marker ranges**:
named intervals, for example the window in which an attack can be chained into a combo. They are stored in a CAM file
(see :doc:`animationMarkersFormat`), which names a CMF file and holds the markers of some of its animations. An
AnimationSample node or an animation of a blend space node whose asset is a CAM file (a path ending in ``.cam``, in any
case) plays its animation from that CMF file, selected by the animation name of the node like for a CMF file, with the
markers the CAM file has for that animation. An animation without markers in the CAM file plays without markers.

Markers and ranges only matter while the animation contributes to the pose, that is while its weight is above 0 (see
`Sync Groups`_ for how weights are shared). Instances report them to listeners (see `Marker Events`_):

* **Markers** are reported when playback crosses them. Playback moving forward crosses the markers after its previous
  time up to and including its new time; moving backward, the markers before its previous time down to and including
  its new time. A looping animation crosses its markers again in every cycle, also several times in one update, up to
  64 cycles. An animation that starts, or restarts because its state is entered, crosses the markers at its start,
  including those at time 0. An animation that starts to contribute to the pose in the middle crosses no markers in
  that update.
* **Ranges** begin and end. A range is active while an animation that contributes to the pose is inside it; it
  includes both ends. It begins when playback enters it, when the animation starts to contribute to the pose while
  inside it, or when the animation restarts inside it. It ends when playback leaves it, when the animation stops
  contributing to the pose, or when the animation restarts. A non-looping animation that stopped at the end of a range
  stays inside it, a range covering a whole looping animation doesn't end when the animation loops, and a range of no
  length begins and ends when playback crosses it.

The playback of sync group followers and synchronized blend spaces crosses the markers on the way to their new time,
and so does an animation driven by its ``time`` input; a jump by more than half of a looping animation is taken as a
wrap. Animations in the base input of an AdditiveBlend node report nothing, because that input has weight 0.

Several nodes can play the same animation of a CAM file, for example in a blend of two copies or in a crossfade. A
marker that several of them cross in the same update is reported once, with the sum of their weights. A range begins
when the first of them enters it and ends when the last of them leaves it, so the begin and end events of a range always alternate.

Times past the end of the animation are clamped to its end.

Assets
^^^^^^

The network references a CMF file with the skeleton it animates (optional, see `Scalar Curves`_), and AnimationSample nodes and blend space nodes
reference CMF files with animations, or CAM files that name a CMF file and hold markers of its animations (see
`Animation Markers`_). The
skeleton can't come from a CAM file. NetworkReference nodes reference CAN files. Files are referenced by asset path. Paths are resolved by an
asset loader that the application provides (see `The Asset Loader`_), unless a file with the same path is embedded in
the network (see `Embedding Assets`_).

Animation channels are matched to the bones of the network skeleton by bone name, so animations don't have to use
the same bone order or contain all bones. Bones that an animation doesn't animate keep their rest pose.

Node Reference
--------------

.. list-table::
    :header-rows: 1
    :widths: 18 40 12 30

    * - Node
      - Inputs
      - Output
      - Settings
    * - Output
      - pose (Pose)
      - \-
      - In subgraphs: socket name and type
    * - SubgraphInput
      - \-
      - declared type
      - Socket name and type (subgraphs only)
    * - Parameter
      - \-
      - Float
      - Network parameter
    * - AnimationSample
      - time, loop (Boolean, default 1), speed (default 1) (Float)
      - Pose
      - Asset path (CMF or CAM file), animation name, sync group, sync role
    * - RestPose
      - \-
      - Pose
      - \-
    * - Blend
      - poseA, poseB (Pose), alpha (Float), weights (BoneWeights)
      - Pose
      - \-
    * - Switch
      - selector (Float, Integer), pose0 … poseN-1 (Pose)
      - Pose
      - Number of pose inputs
    * - RandomSwitch
      - pose0 … poseN-1 (Pose)
      - Pose
      - Number of pose inputs, input weights, reroll on activation
    * - AdditiveBlend
      - pose, base, additive (Pose), alpha (Float, default 1), weights (BoneWeights)
      - Pose
      - \-
    * - NamedBoneWeights
      - \-
      - BoneWeights
      - Name of a bone mask of the skeleton, weight of all scalar curves
    * - BoneWeights
      - \-
      - BoneWeights
      - Weights of individual bones by name, weight of other bones, weights of individual scalar curves by name,
        weight of other scalar curves
    * - Subgraph
      - One per SubgraphInput node of its graph
      - One per Output node of its graph
      - The contained graph
    * - Expression
      - One Float per input name
      - Float
      - Expression text, input names
    * - StateMachine
      - \-
      - Pose
      - States (each a graph), transitions, start state, resume on activate
    * - NetworkReference
      - One Float per parameter of the referenced network
      - Pose
      - Network path, input names, overridden inputs
    * - Blend1D
      - x (named by the node), loop (Boolean, default 1), speed (default 1) (Float)
      - Pose
      - Animations with their positions, input name, x range, synchronized, extrapolate speed, smoothing
    * - Blend2D
      - x, y (named by the node), loop (Boolean, default 1), speed (default 1) (Float)
      - Pose
      - Animations with their positions, input names, x and y ranges, synchronized, extrapolate speed, smoothing
    * - AdditiveBlend1D
      - The inputs of Blend1D, pose (Pose), alpha (Float, default 1), weights (BoneWeights)
      - Pose
      - The settings of Blend1D, and the base pose and base time of each animation
    * - AdditiveBlend2D
      - The inputs of Blend2D, pose (Pose), alpha (Float, default 1), weights (BoneWeights)
      - Pose
      - The settings of Blend2D, and the base pose and base time of each animation
    * - RuntimeAnimation
      - pose (Pose)
      - Pose
      - Name, unique in the network

The nodes behave as follows:

* **AnimationSample** samples an animation. Each AnimationSample node has a playhead that advances by the elapsed
  time multiplied by the ``speed`` input. With ``loop`` set to a non-zero value the animation repeats, otherwise it
  stops at its end. When the ``time`` input is connected, the node samples the animation at that time instead of
  using its playhead. With a CAM file, the animation plays with its markers (see `Animation Markers`_).
* **Blend** interpolates between ``poseA`` (alpha 0) and ``poseB`` (alpha 1), see ``cmf::BlendPoses``. Alpha is
  clamped to [0, 1]. With bone weights, the alpha of each bone and scalar curve is multiplied by its weight.
* **AdditiveBlend** adds the difference between ``additive`` and ``base`` to ``pose``, scaled by alpha, see
  ``cmf::BlendAdditivePose``. Its additive space sets whether the difference is computed in local or model space, see
  `Additive Spaces`_.
* **Switch** outputs one of its pose inputs. The selector is truncated: values in [0, 1) select the first input,
  [1, 2) the second one and so on. Values outside the range select the first or last input.
* **RandomSwitch** outputs one of its pose inputs chosen at random, with probabilities proportional to the input
  weights (uniform if no weights are set). It picks a new input when the selected input finishes an animation cycle
  (loops or reaches its end) and, if enabled, when the node becomes active again after not contributing to the pose.
* **NamedBoneWeights** and **BoneWeights** provide bone and scalar curve weights for blends.
* **StateMachine** outputs the pose of its current state, blended with fading states, see `State Machines`_.
* **NetworkReference** outputs the pose of the referenced network, see `Network References`_. A node whose network is
  not set, failed to load or has errors plays the rest pose.
* **Blend1D** blends the two animations around the value of its x input, see `1D Blends`_. A node without animations
  plays the rest pose.
* **Blend2D** blends the corners of the triangle around the point of its x and y inputs, see `2D Blends`_. A node
  without animations plays the rest pose.
* **AdditiveBlend1D** and **AdditiveBlend2D** blend the differences of their animations to their base poses like
  Blend1D and Blend2D nodes, and add the result to ``pose``, see `Additive Blends`_. A node without animations passes
  ``pose`` through.
* **RuntimeAnimation** plays animations that the game chooses at runtime over ``pose``, and passes ``pose`` through
  while it plays none, see `Runtime Animations`_. Its name must not be empty, and no other RuntimeAnimation node in any
  graph of the network may have the same name. RuntimeAnimation nodes of referenced networks always pass ``pose``
  through.

Building Networks
-----------------

``cmf::AnimationNetworkBuilder`` holds the root graph (``GetRootGraph``), the control parameters, the skeleton
reference and embedded assets. Graphs are edited with ``cmf::AnimationGraphBuilder``: nodes are added with
``AddNode``, configured with type specific setters and connected with ``Connect``. Nodes are referenced by
``cmf::AnimationNodeId`` handles, sockets by a node handle and a socket index.

The following network blends between an idle and a walk animation based on a ``speed`` parameter:

.. code-block:: cpp

    #include <cmf/animationnetworkbuilder.h>

    cmf::AnimationNetworkBuilder builder( loader );
    builder.SetSkeleton( "characters/soldier.cmf", "" );

    cmf::AnimationParameter speed;
    speed.name = "speed";
    speed.minValue = 0.f;
    speed.maxValue = 4.f;
    const uint32_t speedIndex = builder.AddParameter( speed );

    auto& graph = builder.GetRootGraph();
    const auto output = graph.AddNode( cmf::AnimationNodeType::Output );
    const auto idle = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
    const auto walk = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
    const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
    const auto parameter = graph.AddNode( cmf::AnimationNodeType::Parameter );
    const auto alpha = graph.AddNode( cmf::AnimationNodeType::Expression );

    graph.SetAnimation( idle, "characters/soldier_idle.cmf", "idle" );
    graph.SetAnimation( walk, "characters/soldier_walk.cmf", "walk" );
    graph.SetParameter( parameter, speedIndex );
    graph.SetExpression( alpha, "min( speed, 1 )", { "speed" } );

    graph.Connect( { parameter, 0 }, { alpha, 0 } );
    graph.Connect( { idle, 0 }, { blend, 0 } );
    graph.Connect( { walk, 0 }, { blend, 1 } );
    graph.Connect( { alpha, 0 }, { blend, 2 } );
    graph.Connect( { blend, 0 }, { output, 0 } );

    if( !builder.IsReady() )
    {
        for( const auto& error : builder.GetErrors() )
        {
            // Report the problem, for example an unconnected input
        }
    }
    for( const auto& warning : builder.GetWarnings() )
    {
        // Report problems that don't prevent evaluation, for example a missing animation
    }
    std::vector<uint8_t> file;
    const auto saved = builder.Save( file );
    if( !saved )
    {
        // saved.error describes the problem, for example an animation missing from an embedded file
    }

Editing operations return a ``cmf::ValidationResult`` describing why an operation failed, for example a connection
between sockets of different types or a connection that would create a cycle. ``GetErrors`` lists problems that
prevent the network from being evaluated, such as unconnected pose inputs. ``GetWarnings`` lists problems that the
network works around, such as animations missing from their files. Both only check used nodes (see
`Graphs, Nodes and Sockets`_): a Blend node that isn't connected to anything yet is not an error. Networks with
errors can still be saved; ``cmf::AnimationNetwork`` reports the errors when it loads them. Saving only fails if a
skeleton or animation referenced from an embedded file is missing (see `Embedding Assets`_).

The type specific settings of a node are returned by ``GetSettings``, for example
``graph.GetSettings<cmf::AnimationSampleSettings>( idle )``.

Building State Machines
^^^^^^^^^^^^^^^^^^^^^^^

States are added to a StateMachine node with ``AddState``, which returns the index of the state. ``GetStateGraph``
returns the graph of a state; it is edited like any other graph. Transitions are added with ``AddTransition``:

.. code-block:: cpp

    const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
    graph.Connect( { machine, 0 }, { output, 0 } );

    // Adds a state that plays an animation
    auto addState = [&]( const char* name, const char* animation, bool loop ) {
        const uint32_t state = graph.AddState( machine, name );
        auto& stateGraph = *graph.GetStateGraph( machine, state );
        const auto stateOutput = stateGraph.AddNode( cmf::AnimationNodeType::Output );
        const auto sample = stateGraph.AddNode( cmf::AnimationNodeType::AnimationSample );
        stateGraph.SetAnimation( sample, "characters/soldier_anims.cmf", animation );
        stateGraph.SetInputConstant( { sample, 1 }, loop ? 1.f : 0.f ); // the loop input
        stateGraph.Connect( { sample, 0 }, { stateOutput, 0 } );
        return state;
    };
    const uint32_t idle = addState( "Idle", "idle", true );
    // The jump doesn't loop, so that it finishes
    const uint32_t jump = addState( "Jump", "jump", false );

    cmf::AnimationTransition start;
    start.fromState = idle;
    start.toState = jump;
    start.expression = "jumping"; // a control parameter of the network
    start.duration = 0.2f;
    graph.AddTransition( machine, start );

    cmf::AnimationTransition land;
    land.fromState = jump;
    land.toState = idle;
    land.condition = cmf::AnimationTransitionCondition::AnimationFinished;
    land.duration = 0.3f;
    graph.AddTransition( machine, land );

The first state is the start state until ``SetStartState`` changes it. ``RemoveState`` removes a state together with
its graph and its transitions; later states shift down. ``SetTransition`` and ``AddTransition`` accept expressions
that don't parse, because renaming a parameter can also break an expression; ``GetErrors`` reports them, and
``ValidateTransition`` checks a transition beforehand, for example while the user types.

Building Signals
^^^^^^^^^^^^^^^^

Signals (see `Signals`_) are added to the network with ``AddSignal``. Actions and transitions reference parameters
and signals by index:

.. code-block:: cpp

    const uint32_t hitParameter = builder.AddParameter( { "hitStrength", 0.f, 0.f, 1.f } );

    cmf::AnimationSignal hit;
    hit.name = "hit";
    hit.argumentNames = { "strength" };
    hit.actions.push_back( { cmf::AnimationSignalActionType::SetParameter, hitParameter, "strength" } );
    const uint32_t hitSignal = builder.AddSignal( hit );

    cmf::AnimationTransition flinch;
    flinch.fromState = idle;
    flinch.toState = flinchState;
    flinch.condition = cmf::AnimationTransitionCondition::Signal;
    flinch.signal = hitSignal;
    flinch.expression = "strength > 0.2"; // optional guard
    graph.AddTransition( machine, flinch );

``SetSignal`` changes a signal and ``FindSignal`` looks one up by name. Names must be unique and not empty, and so must
the argument names of a signal. Like transitions, actions accept expressions that don't parse and actions without a
parameter; ``GetErrors`` reports them, and ``ValidateSignalExpression`` checks an expression beforehand. ``RemoveSignal``
and ``RemoveParameter`` leave transitions and actions that referenced the removed item without one (``can::NO_INDEX``);
``Save`` fails while a Signal transition has no signal or an action has no parameter.

Setting Up Sync Groups
^^^^^^^^^^^^^^^^^^^^^^

``SetSyncGroup`` and ``SetSyncRole`` put AnimationSample nodes in a sync group (see `Sync Groups`_):

.. code-block:: cpp

    // Walk and run blended by speed; the heavier one leads and the other one keeps in step
    for( const auto sample : { walk, run } )
    {
        graph.SetSyncGroup( sample, "locomotion" );
    }
    // A breathing layer that never sets the pace
    graph.SetSyncGroup( breathe, "locomotion" );
    graph.SetSyncRole( breathe, cmf::AnimationSyncRole::Follower );

Building 1D Blends
^^^^^^^^^^^^^^^^^^

``SetBlend1D`` sets all settings of a Blend1D node at once (see `1D Blends`_). The builder loads the animation files
through the asset loader, like the files of AnimationSample nodes. ``Save`` stores the animations sorted by position:

.. code-block:: cpp

    const auto locomotion = graph.AddNode( cmf::AnimationNodeType::Blend1D );
    cmf::AnimationBlend1DSettings settings;
    settings.entries = {
        { "characters/soldier_anims.cmf", "walk", 1.5f },
        { "characters/soldier_anims.cmf", "jog", 3.f },
        { "characters/soldier_anims.cmf", "run", 6.f },
    };
    settings.inputName = "speed";
    settings.minX = 0.f;
    settings.maxX = 6.f;
    settings.synchronized = true;
    settings.extrapolateSpeed = true; // a speed of 9 plays the run one and a half times as fast
    settings.smoothing = cmf::AnimationBlendSmoothing::Linear;
    settings.smoothingTime = 1.5f; // seconds to cross the x range
    graph.SetBlend1D( locomotion, settings );
    graph.Connect( { speedNode, 0 }, { locomotion, 0 } );

``SetBlend1D`` accepts settings that can't be evaluated yet, such as two animations at the same position while the
user drags one of them, so that editors can pass through them; ``GetErrors`` reports them.

``SetBlend2D`` sets the settings of a Blend2D node the same way (see `2D Blends`_). Its animations keep the order they
are given in:

.. code-block:: cpp

    const auto strafe = graph.AddNode( cmf::AnimationNodeType::Blend2D );
    cmf::AnimationBlend2DSettings settings;
    settings.entries = {
        { "characters/soldier_anims.cmf", "idle", 0.f, 0.f },
        { "characters/soldier_anims.cmf", "forward", 0.f, 3.f },
        { "characters/soldier_anims.cmf", "backward", 0.f, -3.f },
        { "characters/soldier_anims.cmf", "left", -3.f, 0.f },
        { "characters/soldier_anims.cmf", "right", 3.f, 0.f },
    };
    settings.inputNameX = "sideways";
    settings.inputNameY = "forward";
    settings.minX = -3.f;
    settings.maxX = 3.f;
    settings.minY = -3.f;
    settings.maxY = 3.f;
    settings.synchronized = true;
    settings.smoothingX = cmf::AnimationBlendSmoothing::EaseInOut;
    settings.smoothingTimeX = 0.5f; // seconds to cross the x range
    settings.smoothingTimeY = 0.25f;
    graph.SetBlend2D( strafe, settings );
    graph.Connect( { sidewaysNode, 0 }, { strafe, 0 } );
    graph.Connect( { forwardNode, 0 }, { strafe, 1 } );

``SetAdditiveBlend1D`` and ``SetAdditiveBlend2D`` set the settings of AdditiveBlend1D and AdditiveBlend2D nodes (see
`Additive Blends`_). Their settings have the fields of the Blend1D and Blend2D settings and an ``additiveSpace`` (see
`Additive Spaces`_), and their animations add a base pose and base time:

.. code-block:: cpp

    const auto lean = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
    cmf::AnimationAdditiveBlend1DSettings settings;
    cmf::AnimationAdditiveBlend1DEntry left;
    left.assetPath = "characters/soldier_additive.cmf";
    left.animationName = "lean_left";
    left.x = -1.f;
    left.basePose = cmf::AnimationAdditiveBasePose::AnimationFrame;
    left.baseTime = 0.f; // relative to the first frame of the animation
    auto right = left;
    right.animationName = "lean_right";
    right.x = 1.f;
    settings.entries = { left, right };
    settings.inputName = "lean";
    settings.minX = -1.f;
    settings.maxX = 1.f;
    settings.additiveSpace = cmf::AnimationAdditiveSpace::ModelRotation; // lean around the axes of the model
    graph.SetAdditiveBlend1D( lean, settings );
    graph.Connect( { leanNode, 0 }, { lean, 0 } );
    graph.Connect( { locomotion, 0 }, { lean, 3 } ); // the pose input
    graph.Connect( { upperBody, 0 }, { lean, 5 } ); // optional bone weights

``SetAdditiveBlend`` sets the additive space of an AdditiveBlend node:

.. code-block:: cpp

    graph.SetAdditiveBlend( aim, { cmf::AnimationAdditiveSpace::ModelTransform } );

Referencing Networks
^^^^^^^^^^^^^^^^^^^^

``SetNetworkReference`` sets the CAN file a NetworkReference node plays. The builder loads the file through the asset
loader, together with the networks it references, to find its parameters and reference cycles.
``RefreshReferenceInputs`` then creates one input per parameter of the referenced network; it fails while the network
isn't loaded. The inputs are kept when the network path changes, so call it again after setting a new network:

.. code-block:: cpp

    const auto locomotion = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
    graph.SetNetworkReference( locomotion, "characters/locomotion.can" );
    graph.RefreshReferenceInputs( locomotion ); // one input per parameter, for example "speed"
    graph.Connect( { speedNode, 0 }, { locomotion, 0 } );

    // Use a constant for the second input instead of the default value of the parameter
    graph.SetInputConstant( { locomotion, 1 }, 0.5f );
    graph.SetReferenceInputOverridden( { locomotion, 1 }, true );

``SetReferenceInputs`` sets the inputs explicitly, for example when a tool restores a network from its own files.
Edges, constants and overrides of inputs stay with the input name when the inputs change, and edges to removed inputs
are removed. ``AreReferenceInputsOutOfDate`` tells whether the inputs still match the parameters of the referenced
network, and ``GetReferencedNetwork`` returns the loaded network, for example to show the default values of its
parameters.

``GetErrors`` reports references that form a cycle. A network can't reference itself through other networks, but the
builder doesn't know where the network is exported to; ``SetOwnPath`` tells it, so that a referenced network that
references that path is reported too.

CAN files are meant for playback and can't be loaded back into a builder: they only contain the parts of embedded
files that the network uses. Tools keep the editable network in their own files and export CAN files from it; CanEdit,
for example, saves ``.cane`` documents (see :doc:`../canedit/canedit`).

Only used nodes are saved, together with the graphs, assets and embedded animations they need. Unused nodes, the
graphs of unused Subgraph and StateMachine nodes, and edges to unused nodes are left out.

Node handles are not stored in the file: nodes are renumbered without removed and unused nodes when saved.
``GetSaveLayout`` returns the graphs and nodes in the order they are saved, which lets tools find nodes of the saved
file, for example to show runtime state in an editor. ``GetLayout`` numbers the graphs and nodes the same way, but
includes the unused ones; tools use it to refer to every node of the network by position, for example to keep their
own data, such as node positions, in their own files. CAN files don't store such data (see
:doc:`animationNetworkFormat`):

.. code-block:: cpp

    // Store a position per node, keyed by its location in the network
    const auto layout = builder.GetLayout();
    for( size_t graphIndex = 0; graphIndex < layout.size(); ++graphIndex )
    {
        for( size_t nodeIndex = 0; nodeIndex < layout[graphIndex].nodes.size(); ++nodeIndex )
        {
            WritePosition( graphIndex, nodeIndex, GetPosition( layout[graphIndex].nodes[nodeIndex] ) );
        }
    }
    std::vector<uint8_t> file;
    builder.Save( file );

Copying Networks
^^^^^^^^^^^^^^^^

``AnimationNetworkBuilder::CopyFrom`` replaces a network with a copy of another one. Nodes keep their handles in the
copy, and their subgraphs and state graphs are found with the same handles, so a tool can change the copy and still
match its nodes to the original. CanEdit uses this to preview the pose of any edge: it connects the edge to the output
of a copy and evaluates the copy, while the edited network stays unchanged.

.. code-block:: cpp

    cmf::AnimationNetworkBuilder preview( loader );
    preview.CopyFrom( builder );
    auto& root = preview.GetRootGraph();
    root.Disconnect( { root.GetOutputNode(), 0 } );
    root.Connect( { sampleNode, 0 }, { root.GetOutputNode(), 0 } ); // sampleNode is a handle from builder

The copy requests its assets through its own loader; with a loader that keeps loaded files, such as the editor
loaders, they are available right away.

Node Types
^^^^^^^^^^

``cmf::GetAnimationNodeTypeInfo`` describes a node type: its name, how its sockets are defined and the names, types
and default constants of its fixed inputs. ``cmf::ANIMATION_NODE_TYPES`` lists every node type, so tools can list
node types without creating nodes:

.. code-block:: cpp

    for( const auto type : cmf::ANIMATION_NODE_TYPES )
    {
        const auto info = cmf::GetAnimationNodeTypeInfo( type );
        // info.name, info.inputs[0 .. info.inputCount), info.outputType, ...
    }

To check a node type that comes from untrusted data, such as a value read from a file, use
``cmf::can::IsDefinedNodeType``.

Value Kinds
^^^^^^^^^^^

Float sockets always carry a float, but some inputs only use part of the range. ``cmf::AnimationValueKind`` describes
it, so that editors can show a fitting control:

* **Number**: any value. Most Float inputs, and all inputs declared by a node (Expression inputs, subgraph interface
  sockets).
* **Boolean**: 0 for false and 1 for true, for example the ``loop`` input of AnimationSample. Networks treat any value
  other than 0 as true.
* **Integer**: whole numbers, for example the ``selector`` input of Switch. Networks truncate fractional values.

The kind is part of the node type description (``AnimationSocketInfo::valueKind``) and is not stored in files.
``AnimationGraphBuilder::GetInputValueKind`` returns the kind of any input, for example to choose an editor control:

.. code-block:: cpp

    const cmf::AnimationSocketRef input = { node, socket };
    switch( graph.GetInputValueKind( input ) )
    {
    case cmf::AnimationValueKind::Boolean: // show a checkbox
    case cmf::AnimationValueKind::Integer: // show an integer field
    case cmf::AnimationValueKind::Number:  // show a float field
        break;
    }

The kind is only a hint: ``SetInputConstant`` accepts any value, and networks evaluate any value as described above.

Embedding Assets
^^^^^^^^^^^^^^^^

``AnimationNetworkBuilder::EmbedAsset`` adds a CMF file to the network. References to its path then resolve to the
embedded file instead of going through the asset loader. This makes a network self-contained, at the cost of a
larger file.

The builder keeps the whole file, but ``Save`` only stores what the network uses from it: the skeleton, if the
skeleton reference points to the file, and the animations that AnimationSample nodes sample from it. Meshes and
unused skeletons and animations are left out, so embedding a character file with meshes doesn't add the meshes to the
network. ``Save`` fails if the network references a skeleton or animation that the embedded file doesn't contain:

.. code-block:: cpp

    builder.EmbedAsset( "characters/soldier.cmf", ReadFile( "characters/soldier.cmf" ) );
    builder.SetSkeleton( "characters/soldier.cmf", "" );
    graph.SetAnimation( idle, "characters/soldier.cmf", "idle" );

    std::vector<uint8_t> file;
    const auto saved = builder.Save( file ); // Stores the first skeleton and the "idle" animation of the file

``EmbedAsset`` also accepts CAN files. ``Save`` stores the networks of an embedded CAN file in the saved file, and
NetworkReference nodes that reference its path play the embedded network. A referenced network may itself reference
other CAN files: those references are embedded too if their paths are embedded in the builder, otherwise they stay
external and are loaded through the asset loader at runtime. Networks that an embedded file embeds itself are always
stored. Embedded CAN files with identical contents are stored once:

.. code-block:: cpp

    builder.EmbedAsset( "characters/locomotion.can", ReadFile( "characters/locomotion.can" ) );
    // Also embed the networks locomotion.can references, so that the saved file is self-contained
    builder.EmbedAsset( "characters/turns.can", ReadFile( "characters/turns.can" ) );

CAM files can't be embedded: ``EmbedAsset`` rejects them, and animations played with markers always load their CAM
file and the CMF file it names through the asset loader. Embedding the CMF file a CAM file names doesn't change that.

``GetAssetMarkers`` returns the contents of a loaded CAM file the network references, and ``GetAnimation`` the
animation an AnimationSample node or blend space animation plays, also when it plays a CAM file. Editors use them,
with ``cmf::cam::FindAnimationMarkers``, to show the markers of a node.

Metadata
^^^^^^^^

Like CMF files, CAN files can store metadata: key-value string pairs that describe the file, for example where it
comes from. The network doesn't use them. ``AnimationNetworkBuilder::SetMetadata`` adds or changes an entry and
``RemoveMetadata`` removes one; keys must not be empty. ``Save`` stores the entries in the Metadata section of the
file, and ``AnimationNetwork::GetMetadata`` returns them after loading, or ``nullptr`` if the file has none:

.. code-block:: cpp

    builder.SetMetadata( "source", "characters/soldier.cane" );

    // After loading the saved file
    if( const cmf::Metadata* metadata = network.GetMetadata() )
    {
        for( const auto& entry : metadata->entries )
        {
            // cmf::ToStdString( entry.key ), cmf::ToStdString( entry.value )
        }
    }

Playing Networks
----------------

Loading
^^^^^^^

``cmf::AnimationNetwork::Load`` takes ownership of the contents of a CAN file and starts loading the external
assets. The network reads its description directly from the file buffer and doesn't allocate memory per node.
Malformed files are rejected, see `Errors`_.

.. code-block:: cpp

    #include <cmf/animationnetwork.h>

    cmf::AnimationNetwork network( loader );
    auto result = network.Load( ReadFile( "characters/soldier.can" ) );
    if( !result )
    {
        // result.error describes the problem
    }

Referenced networks are loaded the same way, together with their own assets. Assets may load asynchronously.
``IsReady`` returns true once all assets, including the referenced networks and their assets, are loaded and the
network has no errors;
at that point the network prepares itself for evaluation. ``HasPendingAssets`` and ``GetErrors`` tell why a network
isn't ready yet. A network with warnings is ready; ``GetWarnings`` lists what it works around.

Instances
^^^^^^^^^

Create an instance per animated object once the network is ready. Every frame, set the control parameters, advance
time with ``Update`` and compute the pose with ``Evaluate``:

.. code-block:: cpp

    #include <cmf/animationnetworkinstance.h>

    cmf::AnimationNetworkInstance instance( network );
    const uint32_t speedParameter = instance.FindParameter( "speed" ); // look up once

    // Every frame
    instance.SetParameter( speedParameter, characterSpeed );
    instance.Update( deltaTime );
    instance.Evaluate();
    const cmf::Transform* localTransforms = instance.GetLocalTransforms(); // one per skeleton bone

The result contains local bone transforms. Use ``GetPose`` to copy them to a ``cmf::SkeletonPose`` and
``cmf::ComputeWorldTransforms`` to compute world transforms.

``Update`` advances time and makes every decision; ``Evaluate`` computes the pose:

* ``Update`` applies the parameter values set since the last update, advances the playheads of all AnimationSample
  nodes, including the ones that don't contribute to the pose, so that they stay in sync when they become active
  again, advances the state time and the blends of the state machines that contributed to the pose, takes state
  machine transitions, rerolls RandomSwitch nodes and decides which nodes contribute to the pose.
* ``Evaluate`` computes the pose decided by the last ``Update`` and changes nothing. It only evaluates the nodes that
  contribute to the result: a Blend with alpha 0 doesn't evaluate its second input, and a Switch only evaluates the
  selected input. ``Evaluate`` returns false until ``Update`` has been called once.

Parameters set with ``SetParameter`` take effect at the next ``Update``; ``GetParameter`` returns the new value right
away. To apply changed parameters without advancing time, for example while an editor preview is paused, call
``Update( 0 )``.

Signals (see `Signals`_) are triggered by an index looked up once with ``FindSignal``. Arguments the signal doesn't
declare are ignored, missing ones are 0, and signals the network doesn't know are ignored:

.. code-block:: cpp

    const uint32_t hitSignal = instance.FindSignal( "hit" ); // INVALID_SIGNAL if the network doesn't know it
    instance.TriggerSignal( hitSignal, hitStrength );

Triggered signals are queued and handled by the next ``Update``; after it, ``GetParameter`` returns the values set by
their actions. ``AnimationNetwork`` lists the signals the network reacts to, those of the root network first and then
those only referenced networks declare, with ``GetSignalCount``, ``GetSignalName``, ``GetSignalArgumentCount`` and
``GetSignalArgumentName``; the list is complete once the network is ready. The queue is the only memory an instance
may allocate after it was created, when more signals are triggered between two updates than before.

Because ``Evaluate`` has no side effects, it can be skipped for objects that don't need a pose, for example objects
that are not visible: their state machines keep taking transitions as long as ``Update`` is called. Calling
``Evaluate`` several times after one ``Update`` computes the same pose.

Each instance has its own random number generator for RandomSwitch nodes; pass a seed to the constructor to get
reproducible results.

Debugging
^^^^^^^^^

Tools such as editors inspect the playback state of an instance through a ``cmf::AnimationNetworkDebugView``. The
view is a small handle that refers to the instance; get it once and keep it while the instance exists and isn't moved:

.. code-block:: cpp

    #include <cmf/animationnetworkinstance.h>

    cmf::AnimationNetworkDebugView view = instance.GetDebugView();
    instance.Update( deltaTime );
    const uint32_t state = view.GetCurrentState( graphIndex, nodeIndex );

The queries report the state decided by the last ``Update``. They identify nodes by their graph and node index in the
file (the indices of ``GetSaveLayout``); nodes of referenced networks can't be queried.

``GetCurrentState`` returns the current state of a StateMachine node. ``IsSyncLeader`` tells whether an
AnimationSample node leads its sync group in the last update. ``GetBlend1DInput`` returns the x value a
Blend1D or AdditiveBlend1D node used in the last update, after smoothing, and the input value it moves towards; pass
the first to ``cmf::GetBlend1DWeights`` to get the weights of its animations. ``GetBlend2DInput`` does the same for the
x and y values of a Blend2D or AdditiveBlend2D node, for ``cmf::GetBlend2DWeights``. ``GetSampleState`` returns the
local time and the weight of an AnimationSample node, for example to draw its markers with a playhead.

The first ``GetDebugView`` call of an instance also starts recording two things in every ``Update``, which cost some
memory and time and are available from the next ``Update`` (``HasData``):

* ``GetInputWeight`` returns how the pose flowing through the edge into a pose input of a node weighs in the output of
  the network, and whether it is computed at all. Inputs can be computed with weight 0, for example the base input of
  an AdditiveBlend node. The weights follow the edges through subgraphs and into state graphs; a pose that reaches the
  output in several ways sums their weights.
* ``GetStateMachineState`` returns the states a StateMachine node blends, from the oldest to the current one, with the
  transition that entered each state and its blend progress, and the weight of the node in the output. It also counts
  the transitions taken and keeps the last one: a transition without a duration replaces all blended states at once,
  so the count is the only way to see that it was taken.

.. code-block:: cpp

    cmf::AnimationNetworkDebugView::StateMachineState state;
    if( view.GetStateMachineState( graphIndex, nodeIndex, state ) && state.transitionCount != lastCount )
    {
        // state.lastTransition was taken since the last check
        lastCount = state.transitionCount;
    }

Transitions are numbered in the order of ``AnimationStateMachineSettings::transitions``, the same order as in the CAN
file.

Runtime Animations
^^^^^^^^^^^^^^^^^^

RuntimeAnimation nodes play animations that are not part of the network, for example emotes or interactions chosen by
the game. Prepare an animation for a network once with ``AnimationNetwork::PrepareRuntimeAnimation``, then play it on
any number of instances on a node found with ``FindRuntimeAnimationNode``:

.. code-block:: cpp

    // Once the network is ready; the CMF data (and the CAM file, if any) must outlive the prepared animation
    std::vector<std::string> warnings;
    std::shared_ptr<const cmf::RuntimeAnimation> wave = network.PrepareRuntimeAnimation( cmfData.animations[0], camFile, &warnings );

    const uint32_t upperBody = instance.FindRuntimeAnimationNode( "UpperBody" ); // look up once

    cmf::AnimationNetworkInstance::RuntimeAnimationSettings settings;
    settings.blendIn = cmf::cam::BlendSettings{ 0.2f, cmf::cam::BlendCurve::EaseInOut };
    // blendOut isn't set: the blend out of the CAM file entry of the animation is used
    instance.PlayRuntimeAnimation( upperBody, wave, settings );

    // Later, for example when the player moves: fade out over 0.3 seconds...
    instance.StopRuntimeAnimation( upperBody, 0.3f );
    // ...or with the blend out the animation was played with
    instance.StopRuntimeAnimation( upperBody );

Preparing binds the curves of the animation to the bones and scalar curves of the network by name; curves of unknown
bones are ignored, and scalar curves the network doesn't animate are added to the instances that play the animation
(see `Scalar Curves of Runtime Animations`_). It returns nullptr, with a warning, if the network isn't ready or the
animation animates none of its bones and no scalar curve. With a CAM file, the markers and curves of the entry named
like the animation are used, and its curves replace the ``Other`` channels of the animation with the same names (see
`Scalar Curves`_), and its blend settings are the defaults of the animation (see `Blend Settings of Runtime
Animations`_); without such an entry the animation plays without markers, with a warning. A prepared animation doesn't change,
so instances on several threads can play it at the same time. It only fits the network that prepared it, until the
network loads another file: ``PlayRuntimeAnimation`` rejects other animations and returns false.

Playback follows these rules:

* ``PlayRuntimeAnimation`` and ``StopRuntimeAnimation`` take effect at the next ``Update``; when they are called
  several times on a node before it, only the last call counts. The update that starts an animation shows it at its
  start time without advancing it.
* The animation replaces the bones and scalar curves it animates; the others keep ``pose``. It fades in over the time
  of ``blendIn``. A non-looping animation fades out over the time of ``blendOut`` so that it reaches weight 0 at its
  end; if the blend times add up to more than its playback time, both are scaled down to fit. A looping animation
  plays until it is stopped or replaced. ``StopRuntimeAnimation`` fades it out from its current weight over the given
  time, or, without a time, over the time of the ``blendOut`` it was played with, not scaled down and also for
  looping animations. If it is fading out already and would reach 0 sooner that way, it keeps doing so; otherwise the
  fade restarts from its current weight.
* The curves of ``blendIn`` and ``blendOut`` shape the fades: ``Linear`` (the default) changes the weight at a
  constant rate, and ``EaseInOut`` starts and ends the change slowly (smoothstep). The fade-in uses the curve of
  ``blendIn``; the fade-out at the end and the one started by ``StopRuntimeAnimation`` use the curve of ``blendOut``.
  When the two fades overlap, the lower weight counts.
* ``speed`` scales the playback like the speed of AnimationSample nodes; a negative speed plays backwards, and a
  non-looping animation then ends at its start. ``startTime`` is clamped to the animation, or wrapped if it loops.
* Playing another animation on a node fades the previous one out over the time and along the curve of the
  ``blendIn`` of the new one. A node plays at most two animations: a third one drops the one that is fading out
  at once.
* The animation keeps playing while the node doesn't contribute to the pose. Runtime animations don't count as
  finishing an animation cycle (for RandomSwitch nodes) and don't join sync groups.
* Animations with markers report them like AnimationSample nodes, with their weight on the node (see
  `Animation Markers`_). A range ends when the animation has faded out. An animation prepared with the same CAM file
  the network loaded shares its markers and ranges with the nodes of the network that play the same animation.

``IsRuntimeAnimationPlaying`` tells whether a node plays an animation, including one that is fading in or out or
starts at the next update, and ``AnimationNetworkDebugView::GetRuntimeAnimationState`` returns the animation a node started last with its local
time and weight. The instance keeps a reference to the animations it plays until they have faded out.

.. _animation-runtime-blend-settings:

Blend Settings of Runtime Animations
""""""""""""""""""""""""""""""""""""

How an animation fades in and out usually depends on the animation, not on the code that plays it: a quick gesture
needs shorter blends than a long emote. The entry of an animation in a CAM file can hold its blend in and blend out
(``cam::AnimationMarkers::blendIn`` and ``blendOut``, authored in AnimMarkup), and ``RuntimeAnimationSettings`` only sets
them where the game wants something else:

* ``RuntimeAnimationSettings::blendIn`` and ``blendOut`` are ``std::optional<cam::BlendSettings>``, a blend time with a
  curve. Each one that is set is used as it is, including a time of 0, which doesn't blend.
* Each one that isn't set comes from the animation: ``RuntimeAnimation::GetBlendIn`` and ``GetBlendOut`` return the
  blend settings of the CAM file entry the animation was prepared with, or no blend (0 seconds, ``Linear``) without one.
* ``StopRuntimeAnimation`` without a blend time uses the ``blendOut`` each animation was played with, after this
  fallback.

.. code-block:: cpp

    // The CAM file says how the emote blends; this call only makes it fade in faster
    cmf::AnimationNetworkInstance::RuntimeAnimationSettings settings;
    settings.blendIn = cmf::cam::BlendSettings{ 0.1f };
    instance.PlayRuntimeAnimation( upperBody, emote, settings );

Scalar Curves of Runtime Animations
"""""""""""""""""""""""""""""""""""

A runtime animation can animate scalar curves that no animation of the network animates, for example the blend shapes
of a facial animation chosen by the game, or ``Other`` curves that only some animations carry. Each instance that
plays such an animation adds these scalar curves to its pose, after the scalar curves of the network; the network
itself doesn't change, so preparing an animation stays free of side effects and instances on other threads aren't
affected.

* The scalar curves are added in the ``Update`` that starts the animation, in the order they are first played,
  whatever their type. They keep their index from then on and are never removed: after the animation fades out, they
  are 0 again. ``AnimationNetworkInstance::GetScalarCurveCount``, ``GetScalarCurveName`` and ``GetScalarCurveType``
  describe the scalar curves of the instance; the same functions of ``AnimationNetwork`` only the ones of the
  network.
* Everywhere else in the network the added scalar curves are 0: in the animations of other nodes, in the rest pose
  and in the base poses of additive blend spaces. Blends and additive blends treat them like the other scalar curves.
* BoneWeights and NamedBoneWeights inputs give them the weight they give to the scalar curves they don't list: the
  default curve weight of a BoneWeights node, the curve weight of a NamedBoneWeights node. Weights listed by name for
  scalar curves the network doesn't animate are still ignored.
* An animation that animates every bone and scalar curve of the network hides the pose input of its node only if it
  also animates every scalar curve that was added to the instance.

Marker Events
^^^^^^^^^^^^^

Instances report the markers and ranges of animations played with CAM files (see `Animation Markers`_) to listeners.
There are three kinds of listeners, for markers, range begins and range ends; adding one returns an identifier that
removes it again:

.. code-block:: cpp

    instance.AddMarkerListener( []( const cmf::AnimationMarkerEvent& event ) {
        if( event.name == "Footstep" )
        {
            PlayFootstepSound( event.stringArgument, event.weight );
        }
    } );
    const auto beginId = instance.AddRangeBeginListener( []( const cmf::AnimationMarkerRangeEvent& event ) { OpenWindow( event.name ); } );
    const auto endId = instance.AddRangeEndListener( []( const cmf::AnimationMarkerRangeEvent& event ) { CloseWindow( event.name ); } );

    // Later
    instance.RemoveRangeBeginListener( beginId );
    instance.RemoveRangeEndListener( endId );

Events carry the name and arguments of the marker or range, its time (or begin and end time), clamped to the
animation. Marker events also carry the weight of the animations that crossed the marker. The strings point into the CAM file and are valid while the network is loaded; copy them to keep
them longer.

``Update`` calls the listeners after it made all decisions, in the order the events happened during the update.
Listeners may add and remove listeners, which takes effect from the next event, but must not call ``Update`` or
``EndAllRanges`` of the instance that calls them.

Each begin of a range is followed by exactly one end, as long as the instance plays. ``EndAllRanges`` ends all active
ranges and reports them right away, for example before an object is removed from the game; animations that still
contribute to the pose begin their ranges again in the next ``Update``. The destructor doesn't report active ranges.
Listeners added while a range is active only receive its end.

.. _animation-asset-loader:

The Asset Loader
----------------

Applications implement ``cmf::AnimationAssetLoader`` to load the CMF and CAN files referenced by networks. The loader
is passed to the constructors of ``AnimationNetworkBuilder`` and ``AnimationNetwork``:

.. code-block:: cpp

    class GameAssetLoader : public cmf::AnimationAssetLoader
    {
    public:
        void RequestLoadCmf( std::string_view path, CmfCallback onLoaded ) override
        {
            // Start loading; call onLoaded( data ) with the loaded cmf::Data, or onLoaded( nullptr ) on failure
        }

        void ReleaseCmf( std::string_view path ) override
        {
            // The network no longer needs the asset
        }

        void RequestLoadNetwork( std::string_view path, NetworkCallback onLoaded ) override
        {
            // Start loading a CAN file; once it is read:
            if( cmf::can::ValidateFile( file.data(), file.size() ) )
            {
                onLoaded( &cmf::can::GetNetworks( file.data() ) );
            }
            else
            {
                onLoaded( nullptr );
            }
        }

        void ReleaseNetwork( std::string_view path ) override
        {
            // The network no longer needs the CAN file
        }

        void RequestLoadCam( std::string_view path, CamCallback onLoaded ) override
        {
            // Start loading a CAM file; once it is read:
            if( cmf::cam::ValidateFile( file.data(), file.size() ) )
            {
                onLoaded( &cmf::cam::GetMarkerFile( file.data() ) );
            }
            else
            {
                onLoaded( nullptr );
            }
        }

        void ReleaseCam( std::string_view path ) override
        {
            // The network no longer needs the CAM file
        }
    };

``RequestLoadNetwork`` and ``ReleaseNetwork`` are only needed for networks with NetworkReference nodes, and
``RequestLoadCam`` and ``ReleaseCam`` for networks that play animations with markers. Their default implementations
report a failure, so a loader that doesn't implement them plays the rest pose for referenced networks and for
animations referenced through CAM files.

A network loads a CAM file in two steps: it requests the CAM file with ``RequestLoadCam`` and, once that is loaded,
the CMF file the CAM file names with ``RequestLoadCmf``. The animation is loaded when both are; it fails to load if
either fails.

Like CMF data, CAN and CAM files are passed parsed: the loader validates a file once with ``cmf::can::ValidateFile``
(``cmf::cam::ValidateFile``) and passes the result of ``cmf::can::GetNetworks`` (``cmf::cam::GetMarkerFile``), which
reads the file in place. Networks use
the data as given, so a loader must not pass files that failed validation; it reports why a file couldn't be loaded
itself, if it wants to. All networks and builders that reference a file share the loaded data. The file contents must
be aligned to 8 bytes, which ``std::vector<uint8_t>`` buffers are.

The contract between networks and the loader is:

* **Threads**: networks call the request and release functions from one thread, and the loader calls the callbacks
  on that same thread. A callback may be called before the request returns, for example when the asset is cached,
  or later, for example from the application's main loop when a background load completes. Networks don't use any
  synchronization.
* **Ownership**: the loader owns the loaded data. Data passed to a callback must stay valid until ``ReleaseCmf`` (or
  ``ReleaseNetwork`` for CAN files, ``ReleaseCam`` for CAM files) is called for the path.
* **Release**: every ``RequestLoadCmf`` is matched by exactly one ``ReleaseCmf``, every ``RequestLoadNetwork`` by exactly
  one ``ReleaseNetwork`` and every ``RequestLoadCam`` by exactly one ``ReleaseCam``, also when loading is still in
  progress or failed. Callbacks for released requests are
  ignored, so a loader may still deliver them.
* **Lifetime**: the loader must outlive the networks that use it.

Errors
------

Problems are reported in two ways:

* **Malformed files** fail to load: files with a bad signature, version or CRC, sections or data outside the file,
  invalid indices or node types, edges between sockets of different types, inputs with more than one incoming edge,
  cycles, subgraphs that don't form a tree, or embedded networks that reference each other in a cycle.
* **Incomplete networks** load, but aren't ready: ``GetErrors`` lists problems such as a missing skeleton or one that
  comes from a CAM file, a missing
  Output node, unconnected pose inputs, invalid expressions or random weights, and network references that form a
  cycle, also through external files.
* **Missing assets** are worked around, so that networks can be evaluated while assets are missing or being
  authored: an AnimationSample node whose animation is not set, failed to load or doesn't exist plays the rest pose
  (for a CAM file, also when the CAM file or the CMF file it names failed to load, or the animation it names doesn't
  exist),
  a NamedBoneWeights node whose bone mask doesn't exist weights all bones fully, and BoneWeights entries of bones
  that don't exist are ignored. A NetworkReference node whose network is not set, failed to load or has errors plays
  the rest pose; the problems of the referenced network are listed with the location of the node. ``GetWarnings``
  lists these problems.

Memory and Threads
------------------

* A loaded network keeps the file buffer and one entry per referenced asset. When it becomes ready, it prepares the
  evaluation data that all its instances share in a single allocation. Expressions are compiled to bytecode by the
  parser, which uses one allocation per expression.
* An instance allocates its memory in its constructor. ``Update`` and ``Evaluate`` don't allocate memory. The memory
  of an instance holds the parameter values, the playheads, curve evaluation caches and the intermediate poses;
  intermediate poses share memory when they are not needed at the same time.
* Instances of networks that play animations with markers also keep an event buffer. ``Update`` grows it while it is
  too small for the events of an update and reuses it afterwards, so it stops allocating once it has seen the busiest
  update. Listeners are stored in the instance; adding them allocates.
* The first ``Update`` that plays a runtime animation on a node allocates the curve caches and range states of the
  animation, and reuses them for animations that need no more. An ``Update`` that adds scalar curves to the instance
  (see `Scalar Curves of Runtime Animations`_) reallocates the scalar curve values of its poses.
  ``PlayRuntimeAnimation`` and ``StopRuntimeAnimation`` don't allocate. ``PrepareRuntimeAnimation`` allocates the
  bindings of the animation.
* Instances of the same network can be used on different threads at the same time. A single instance must not be
  used by several threads at once.
* The network must outlive its instances. Loading another file into a network invalidates its instances
  (``IsValid`` returns false and ``Evaluate`` does nothing).

Adding a Node Type
------------------

Node types are defined in several places. Switch statements over node types have no default case, and the library
is built with unhandled enum values reported as errors (MSVC warning C4062, ``-Wswitch``), so the compiler lists
the places that need a new case. A new node type needs:

#. A value in ``cmf::can::NodeType`` and an entry in ``cmf::can::NODE_TYPES``. If the node has settings, a structure
   for them and a table for it in ``cmf::can::Graph``. This changes the file format: update
   :doc:`animationNetworkFormat`, and increase ``FILE_VERSION`` once files of the current version are in use.
#. An entry in ``GetNodeTypeInfo`` (``src/cmf/animationnetworkformat.cpp``) describing the name, sockets and default
   input values of the node.
#. Builder support: a settings structure in the ``cmf::AnimationNodeSettings`` variant, setters in
   ``AnimationGraphBuilder``, and reading and writing the settings in the builder serializer.
#. Validation of the node data in ``AnimationNetwork::GetErrors`` and ``AnimationNetworkBuilder::GetErrors``.
#. A compiler handler (``Compiler::GetHandler`` in ``src/cmf/animationnetworkcompiler.cpp``). Nodes that produce
   poses add a pose operation; a new operation type needs an entry in ``GetPoseOpTraits`` and handlers in
   ``AnimationNetworkInstance::GetOperationHandlers`` that mark the inputs the operation needs and execute it.
#. CanEdit support (``src/canedit``): reading and writing the settings in ``networkJson.cpp``, and the palette entry,
   description, summary and diagnostics in ``app/nodeInfo.cpp``.
#. Tests and an entry in the `Node Reference`_.
