CAN File Format
===============

CAN (Carbon Animation Network) files store animation networks (see :doc:`animationNetwork`). The structures are
declared in ``cmf/can.h``, namespace ``cmf::can::v1``.

The format uses the same approach as CMF (see :doc:`fileFormat`): structures are stored as-is, and ``cmf::Span``
members are stored as offsets relative to the span itself, so the data can be used directly from the loaded file
buffer without fix-ups. All structures are free of implicit padding; reserved fields are always zero.

File Structure
--------------

A CAN file consists of:

#. A ``Header`` with the section table.
#. The Network section, holding a ``Networks`` structure. It is always the first section.
#. An optional Metadata section, holding a ``cmf::Metadata`` structure. If present, it is the last section.

Sections start at offsets aligned to 8 bytes and are stored in the order of the section table.

Header
^^^^^^

.. list-table::
    :header-rows: 1
    :widths: 20 20 60

    * - Field
      - Type
      - Description
    * - ``signature``
      - ``uint32_t``
      - ``0x666e6163``, the bytes ``canf``
    * - ``version``
      - ``uint32_t``
      - Format version, currently 1
    * - ``headerSize``
      - ``uint32_t``
      - Size of the header including the section table
    * - ``crc32``
      - ``uint32_t``
      - CRC32 of the rest of the file, starting after this field
    * - ``sections``
      - ``Span<Section>``
      - Section table: offset, size and type (``Network`` or ``Metadata``) of each section

Network Data
------------

``Networks`` is the root structure of the Network section. Its ``networks`` span holds the networks of the file, each
a ``NetworkData`` structure: ``networks[0]`` is the root network, the one the file plays, and the others are networks
embedded in the file for NetworkReference nodes (see `Embedded Networks`_).

``NetworkData`` describes one network:

* ``assets``: the external files the network references, loaded through the asset loader: CMF files with the skeleton
  and animations, CAM files with the markers of animations (see :doc:`animationMarkersFormat`; paths ending in
  ``.cam``), and CAN files referenced by NetworkReference nodes. Each asset has a path; each path appears once.
  An asset is either a CMF file or a CAN file, never both. Assets that no node uses are not loaded.
* ``skeletonAsset`` and ``skeletonName``: the external asset containing the skeleton and its name; an empty name
  selects the first skeleton. ``skeletonAsset`` is ``NO_INDEX`` (``0xffffffff``) if the skeleton is embedded.
* ``skeleton``: the embedded skeleton, a ``cmf::Skeleton``, or empty if the skeleton is external. For an embedded
  skeleton, ``skeletonName`` keeps the name it was referenced by. A network without a skeleton, which only animates
  scalar curves, has ``skeletonAsset`` set to ``NO_INDEX`` and an empty ``skeleton``.
* ``animations``: the embedded animations, ``cmf::Animation`` structures referenced by AnimationSample nodes and
  blend space nodes (Blend1D, Blend2D, AdditiveBlend1D and AdditiveBlend2D).
* ``parameters``: the control parameters, with name, default value and range.
* ``graphs``: the graphs of the network. ``graphs[0]`` is the root graph; the others are subgraphs and state graphs,
  each referenced by exactly one Subgraph node or one state of a StateMachine node.
* ``signals``: the signals the network reacts to. Each ``Signal`` has a unique, non-empty name, up to
  ``MAX_SIGNAL_ARGUMENTS`` (3) unique, non-empty argument names, and its actions in the order they run. A
  ``SignalAction`` has a type (``SetParameter`` is the only one), the index of the parameter it sets and the expression
  of the value, which can use the arguments of the signal by name.

The skeleton of an embedded network or of a network in an external CAN file isn't used: referenced networks are played
with the skeleton of the root network. Its reference is kept to report networks made for a different skeleton.

Embedded Skeletons and Animations
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Embedded skeletons and animations use the CMF structures (see :doc:`fileFormat`), stored in the Network section like
the rest of the network. Only what the network uses is stored: the skeleton of the network and the animations that
AnimationSample and blend space nodes sample, each animation once. Meshes and other skeletons and animations of the embedded CMF
files are left out. References to embedded data are resolved when the network is saved, so embedded data is
referenced by index rather than by name.

Embedded Networks
^^^^^^^^^^^^^^^^^

A NetworkReference node references its network in one of two ways:

* ``assetIndex``: an external CAN file in ``assets``, loaded through the asset loader.
* ``embeddedNetwork``: a network of the same file, an index in ``Networks::networks``. Indices are relative to the
  file that contains the node, so the embedded networks of an external CAN file reference the networks of that file.

At most one of them is set; a node with neither has no network and plays the rest pose. Embedded networks are stored
as complete ``NetworkData`` structures, without an embedded skeleton. References between the networks of a file must
not form a cycle; references through external files are checked when the network is loaded. When
``AnimationNetworkBuilder`` embeds a CAN file, it stores all networks of the file and changes their references to
embedded indices; an embedded network keeps entries in its ``assets`` table for references that became embedded,
which are then unused.

Editor Data
-----------

CAN files only hold what the runtime needs. Editing tools keep their own data, such as node positions, in their own
files and export CAN files from them; CanEdit, for example, saves ``.cane`` documents (see :doc:`../canedit/canedit`).
Tools that associate data with nodes of a saved file refer to nodes by their position in the file: graph index and
node index. The order in which ``AnimationNetworkBuilder::Save`` stores graphs and nodes is returned by
``GetSaveLayout``. The builder only stores nodes that contribute to the result of the network, so every node in a
file is used.

Graphs
^^^^^^

A ``Graph`` contains:

* ``nodes``: the nodes. A ``Node`` stores what all node types have in common: the node type, an optional name, the
  constant values of its inputs (one per input socket, used by unconnected Float inputs) and ``dataIndex``.
* ``edges``: connections from an output socket to an input socket. Sockets are referenced by node index and socket
  index; the sockets of each node type are listed in the node reference of :doc:`animationNetwork`.
* ``interfaceInputs`` and ``interfaceOutputs``: the indices of the SubgraphInput and Output nodes, in the order of the
  sockets they define on the Subgraph node. The root graph and state graphs have no SubgraphInput nodes and at most
  one Output node, of type Pose.
* One table per node type with type specific data. ``Node::dataIndex`` is the index of the node data in the table
  of its type. RestPose and Blend nodes have no data and use ``NO_INDEX``.

.. list-table::
    :header-rows: 1
    :widths: 30 30 40

    * - Node types
      - Table
      - Data
    * - SubgraphInput, Output
      - ``interfaceNodes``
      - Socket type and name
    * - Parameter
      - ``parameterNodes``
      - Parameter index
    * - AnimationSample
      - ``animationSampleNodes``
      - External asset index or embedded animation index, animation name (for a CAM asset, the name of the
        animation in the CMF file the CAM file names), sync group name (empty if none) and ``SyncRole``
    * - Switch
      - ``switchNodes``
      - Number of pose inputs
    * - RandomSwitch
      - ``randomSwitchNodes``
      - Number of pose inputs, flags, input weights
    * - AdditiveBlend
      - ``additiveBlendNodes``
      - Additive space
    * - NamedBoneWeights
      - ``namedBoneWeightsNodes``
      - Bone mask name, weight of all scalar curves (``curveWeight``)
    * - BoneWeights
      - ``boneWeightsNodes``
      - Default weight of bones, default weight of scalar curves (``curveDefaultWeight``), weights of bones by name,
        weights of scalar curves by name (``curveWeights``)
    * - Subgraph
      - ``subgraphNodes``
      - Index of the graph in ``NetworkData::graphs``
    * - Expression
      - ``expressionNodes``
      - Expression text, input names
    * - StateMachine
      - ``stateMachineNodes``
      - Start state, flags, states and transitions
    * - NetworkReference
      - ``networkReferenceNodes``
      - External asset index or embedded network index, inputs
    * - Blend1D
      - ``blend1DNodes``
      - x range, flags, smoothing mode and time, input name, animations with their positions
    * - Blend2D
      - ``blend2DNodes``
      - x and y ranges, flags, smoothing modes and times, blend mode, input names, animations with their positions
    * - AdditiveBlend1D
      - ``additiveBlend1DNodes``
      - Like Blend1D, with the additive space and the base pose of each animation
    * - AdditiveBlend2D
      - ``additiveBlend2DNodes``
      - Like Blend2D, with the additive space and the base pose of each animation
    * - RuntimeAnimation
      - ``runtimeAnimationNodes``
      - Name

A ``StateMachineNode`` stores:

* ``startState``: the index of the start state.
* ``flags``: ``STATE_MACHINE_RESUME_ON_ACTIVATE`` to continue in the previous state, instead of the start state, when
  the node becomes active again.
* ``states``: one ``StateMachineState`` per state, with the index of its graph in ``NetworkData::graphs`` and its
  name.
* ``transitions``: one ``StateMachineTransition`` per transition, with the indices of its source and destination
  states, its condition (``Expression``, ``AnimationFinished``, ``Timeout`` or ``Signal``), the blend duration and the
  timeout in seconds, the expression text, which is the guard of a ``Signal`` condition, and ``signalIndex``, the index
  of the signal in ``NetworkData::signals`` for a ``Signal`` condition and ``NO_INDEX`` otherwise.

A ``NetworkReferenceNode`` stores, besides the referenced network, one ``ReferenceInput`` per input socket: the name
of the parameter of the referenced network that the input feeds, and the flag ``REFERENCE_INPUT_OVERRIDDEN`` if the
input uses its constant instead of the default value of the parameter when it is not connected. Inputs are matched to
parameters by name when the network is loaded.

A ``Blend1DNode`` stores:

* ``minX`` and ``maxX``: the x range of the node.
* ``flags``: ``BLEND_1D_SYNCHRONIZED`` to play the animations in the same phase, and ``BLEND_1D_EXTRAPOLATE_SPEED`` to
  change the playback speed outside the x range.
* ``smoothing`` (``Linear`` or ``EaseInOut``, see ``can::BlendSmoothing``) and ``smoothingTime``, the time in seconds
  the smoothed value takes to cross the x range; 0 disables smoothing.
* ``inputName``: the name of the x input socket; empty means ``x``.
* ``entries``: one ``Blend1DEntry`` per animation, sorted by position: the external asset index or embedded animation
  index and the animation name, like in ``AnimationSampleNode``, and the position ``x``.

A ``Blend2DNode`` stores the same, with a second axis: ``minY`` and ``maxY``, the name of the y input socket in
``inputNameY`` (``inputNameX`` names the x input), ``BLEND_2D_*`` flags, a ``Blend2DEntry`` with ``x`` and ``y`` per
animation, in no particular order, and ``mode``, which is ``Triangulation`` (see ``can::Blend2DMode``). The
triangulation is not stored: networks compute it when they load the file, from the positions scaled by the ranges.
Its axes are smoothed independently: ``smoothingX`` and ``smoothingTimeX`` for x, ``smoothingY`` and
``smoothingTimeY`` for y.

An ``AdditiveBlendNode`` stores the ``additiveSpace`` of an AdditiveBlend node: ``Local``, ``ModelRotation`` or
``ModelTransform`` (see ``can::AdditiveSpace``).

``AdditiveBlend1DNode`` and ``AdditiveBlend2DNode`` store the same fields as ``Blend1DNode`` and ``Blend2DNode``, with
``BLEND_1D_*`` and ``BLEND_2D_*`` flags, and an ``additiveSpace`` like ``AdditiveBlendNode``. Their entries, ``AdditiveBlend1DEntry`` and ``AdditiveBlend2DEntry``, add the
base pose of the animation: ``basePose``, ``RestPose`` or ``AnimationFrame`` (see ``can::AdditiveBasePose``), and
``baseTime``, the time in seconds of the base frame for ``AnimationFrame``. Base poses are not stored: networks sample
them when they prepare the network.

A ``RuntimeAnimationNode`` stores the ``name`` games play animations on the node by. The names of the RuntimeAnimation
nodes of a network, in all of its graphs, must be non-empty and unique. A file that breaks this is well formed, but
``cmf::AnimationNetwork::GetErrors`` reports it and the network doesn't become ready.

Expressions, including the ones of transitions, are stored as text and compiled when the network is loaded, so files
don't depend on the bytecode of the expression parser.

Identical arrays are stored once: when the file is written, spans with identical contents share their data.
Programs that modify a CAN file in place must take into account that a change can affect several spans.

Metadata
--------

The Metadata section stores key-value string pairs that describe the file, for example its origin. The network
doesn't use them. The section holds a ``cmf::Metadata`` structure, the same one CMF files use (see
:doc:`fileFormat`), with span offsets relative to the spans like in the Network section. Keys are non-empty and
unique; ``AnimationNetworkBuilder`` writes the entries sorted by key. The section is left out when there are no
entries.

Validation
----------

``cmf::AnimationNetwork::Load`` rejects files that are not well formed. It checks:

* The signature, version, header size and CRC.
* That the first section is the Network section, that the only other section, if any, is the Metadata section,
  and that the sections lie within the file in table order without overlapping.
* That the spans of the metadata lie within the Metadata section and that its keys are non-empty and unique.
* That the file has a root network, that all spans are aligned and lie within the Network section, and that the
  embedded skeleton and animations are valid. Only the root network may embed a skeleton.
* That all indices are in range: assets, embedded animations, embedded networks, parameters, graphs and node data.
  Each node data entry belongs to one node. The skeleton, each AnimationSample node, each animation of a blend space
  node and each NetworkReference node are either external or embedded, not both. No asset is used both as a CMF file and as a CAN file.
* That the input names of NetworkReference nodes are unique and not empty, and that the references between the
  networks of the file form no cycle.
* That node and socket types are valid, that every node has one constant per input socket and that Switch nodes
  have pose inputs.
* That the start state and the transitions of StateMachine nodes reference existing states, that transition
  conditions are valid and that blend durations are not negative.
* That the sync roles of AnimationSample nodes, the smoothing modes of blend space nodes, the blend modes of Blend2D and
  AdditiveBlend2D nodes, the additive spaces of AdditiveBlend, AdditiveBlend1D and AdditiveBlend2D nodes and the base
  poses of AdditiveBlend1D and AdditiveBlend2D nodes are valid.
* That subgraphs and state graphs form a tree below the root graph.
* That edges connect existing sockets of the same type, that every input has at most one incoming edge and that
  the edges of each graph form no cycle.

All networks of the file are checked. ``cmf::can::ValidateFile`` runs the same checks, without loading the file;
asset loaders use it for the external CAN files referenced by NetworkReference nodes before passing them to networks.
A file the loader can't load is reported as a warning of the node, which plays the rest pose.

Well-formed files may still describe incomplete networks, for example with unconnected pose inputs. Such networks
load, but are not ready for evaluation; ``GetErrors`` describes the problems. Problems the network works around,
such as missing animations, are described by ``GetWarnings``. For example, blend space nodes with animations at the
same position, with an empty range or with a base time that is not finite load, but ``GetErrors`` reports them, and
the network compiler sorts the animations of Blend1D and AdditiveBlend1D nodes in files that don't store them sorted.

Versioning
----------

Adding fields or node data tables changes the size of the structures and therefore requires a new ``FILE_VERSION``.
Adding a node type without data doesn't change the structures, but files using it are rejected by older versions of
the library, which don't know the node type.
