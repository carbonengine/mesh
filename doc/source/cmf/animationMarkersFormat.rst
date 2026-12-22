CAM File Format
===============

CAM (Carbon Animation Markers) files store markers, marker ranges, scalar curves and blend settings of the animations
of a CMF file. Animation networks play an animation with its markers and curves when an AnimationSample node or an
animation of a blend space node references a CAM file instead of a CMF file, report the markers to the game (see
:ref:`animation-markers`) and add the curves to the pose (see :ref:`animation-cam-curves`). Runtime animations
prepared with a CAM file also fade in and out with its blend settings by default (see
:ref:`animation-runtime-blend-settings`). The
structures are declared in
``cmf/cam.h``, namespace ``cmf::cam::v1``; the functions that read and write CAM files are declared in
``cmf/animationmarkers.h``.

The format uses the same approach as CMF and CAN files (see :doc:`fileFormat` and :doc:`animationNetworkFormat`):
structures are stored as-is, and ``cmf::Span`` members are stored as offsets relative to the span itself, so the data
can be used directly from the loaded file buffer. All structures are free of implicit padding; reserved fields are
always zero.

Markers and Ranges
------------------

A **marker** is a named point in time of the animation, for example a footstep. A **marker range** is a named
interval, for example the window in which an attack can be chained into a combo. Both have two arguments that the
library doesn't interpret: a string and a number, which games use for any purpose, for example the surface of a
footstep and its loudness.

A **curve** is a named value that changes over the animation, for example the volume of a sound or the strength of an
effect. Animation networks treat it as a scalar curve of type ``Other`` of the animation, so they blend it like the
``Other`` curves of CMF animations. A curve of a CAM file replaces an ``Other`` curve of the CMF animation with the same
name, which lets designers change a curve without exporting the animation again; ``MorphTarget`` curves with the same
name are different curves and are kept.

Markers, ranges and curves are grouped in **tracks**. Tracks only organize them, for example one track for footsteps
and one for sounds; events of an animation network don't carry the track.

Blend Settings
--------------

Each animation can have a **blend in** and a **blend out**: how long it takes to fade in and out, and along which
curve, when an animation network plays it as a runtime animation. The code that plays the animation can override them
(see :ref:`animation-runtime-blend-settings`). Animations whose blends don't matter keep the default of no blend.

File Structure
--------------

A CAM file consists of:

#. A ``Header`` with the section table.
#. The Markers section, holding a ``MarkerFile`` structure. It is always the first section.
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
      - ``0x666d6163``, the bytes ``camf``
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
      - Section table: offset, size and type (``Markers`` or ``Metadata``) of each section

Marker Data
-----------

``MarkerFile`` is the root structure of the Markers section:

.. list-table::
    :header-rows: 1
    :widths: 20 20 60

    * - Field
      - Type
      - Description
    * - ``cmfPath``
      - ``String``
      - Asset path of the CMF file containing the animations, resolved by the asset loader like the paths of
        networks. Never empty.
    * - ``animations``
      - ``Span<AnimationMarkers>``
      - The markers and blend settings of each animation, sorted by animation name. Animations of the CMF file without
        markers, ranges, curves or blend settings have no entry, so the span can be empty.

``AnimationMarkers`` holds the markers and blend settings of one animation:

.. list-table::
    :header-rows: 1
    :widths: 20 20 60

    * - Field
      - Type
      - Description
    * - ``animationName``
      - ``String``
      - Name of the animation in the CMF file. Never empty, and unique in the file.
    * - ``tracks``
      - ``Span<Track>``
      - The tracks, in authored order
    * - ``blendIn``
      - ``BlendSettings``
      - How the animation fades in when it is played as a runtime animation
    * - ``blendOut``
      - ``BlendSettings``
      - How the animation fades out when it is played as a runtime animation

A ``BlendSettings`` has a ``time`` in seconds, finite and not negative, where 0 means no blend; a ``curve``, a
``BlendCurve`` (``uint8_t``): ``Linear`` (0) or ``EaseInOut`` (1, smoothstep); and three reserved bytes. It takes 8
bytes.

A ``Track`` has a ``name``, ``markers`` sorted by time, ``ranges`` sorted by begin time and ``curves`` sorted by name.
Markers and ranges at the same time keep their authored order.

A ``Marker`` has a ``time`` in seconds from the start of the animation, a ``name``, a ``stringArgument`` and a
``numericArgument``. A ``MarkerRange`` has a ``beginTime`` and an ``endTime`` instead of the time; the range includes
both ends, and ranges of no length (``beginTime`` equal to ``endTime``) are allowed.

A ``Curve`` has a ``name`` and a ``curve``, a ``cmf::AnimationCurve`` like the curves of CMF animations (see
:doc:`fileFormat`), with these restrictions:

* ``valueDimension`` is 1, and ``interpolation`` is ``Step`` or ``Linear``.
* There is at least one key. Key times (``knots``) are finite, not negative and strictly increasing; values are
  finite. Times and values can use any ``ElementType``; AnimMarkup writes ``Float32``.
* The name is not empty, and no other curve of the animation has it, in any of its tracks.

Before its first key and after its last, a curve keeps the value of that key.

Times past the end of the animation are valid in the file, because the file doesn't know the duration of the
animation. Networks clamp the times of markers and ranges to the end of the animation. Curves are sampled at the time
of the animation, so a key after the end only changes the curve before the end.

Metadata
--------

The Metadata section stores key-value string pairs that describe the file, like in CAN files (see
:doc:`animationNetworkFormat`). Keys are non-empty and unique. The section is left out when there are no entries.

The library doesn't interpret the metadata. By convention, the ``previewMeshes`` entry holds a JSON array of the asset
references of the meshes that editors show the animation on, such as ``["res:/characters/soldier.cmf"]``; AnimMarkup
stores its preview meshes there (see :doc:`../animmarkup/animmarkup`).

Writing CAM Files
-----------------

``cmf::SaveAnimationMarkers`` writes a ``MarkerFile`` built with ``cmf::MemoryAllocator``, like CMF data. The
animations, markers and ranges don't have to be sorted: the file stores them sorted, and the structures passed in are
not changed.

.. code-block:: cpp

    #include <cmf/animationmarkers.h>
    #include <cmf/memallocator.h>

    cmf::MemoryAllocator allocator;
    cmf::cam::MarkerFile markers;
    markers.cmfPath = allocator.AllocateString( "res:/characters/soldier.cmf" );

    cmf::cam::AnimationMarkers walk;
    walk.animationName = allocator.AllocateString( "Walk" );
    cmf::cam::Track feet;
    feet.name = allocator.AllocateString( "Feet" );
    cmf::cam::Marker step;
    step.name = allocator.AllocateString( "Footstep" );
    step.time = 0.4f;
    step.stringArgument = allocator.AllocateString( "left" );
    cmf::Modify( feet.markers, allocator ).push_back( step );

    // A curve going from 0 to 1 in the first second
    const std::array<float, 2> times = { 0.f, 1.f };
    const std::array<float, 2> values = { 0.f, 1.f };
    cmf::cam::Curve dust;
    dust.name = allocator.AllocateString( "DustAmount" );
    dust.curve.valueDimension = 1;
    dust.curve.interpolation = cmf::Interpolation::Linear;
    dust.curve.knotCount = 2;
    dust.curve.knots = allocator.AllocateSpan<uint8_t>( sizeof( times ) );
    std::memcpy( dust.curve.knots.data(), times.data(), sizeof( times ) );
    dust.curve.values = allocator.AllocateSpan<uint8_t>( sizeof( values ) );
    std::memcpy( dust.curve.values.data(), values.data(), sizeof( values ) );
    cmf::Modify( feet.curves, allocator ).push_back( dust );

    cmf::Modify( walk.tracks, allocator ).push_back( feet );
    // Played as a runtime animation, Walk fades in over 0.2 seconds by default
    walk.blendIn = { 0.2f, cmf::cam::BlendCurve::EaseInOut };
    cmf::Modify( markers.animations, allocator ).push_back( walk );

    std::vector<uint8_t> file;
    const auto result = cmf::SaveAnimationMarkers( markers, file );

Saving fails if the CMF path or an animation name is empty, two animations have the same name, a time is negative or
not finite, a range ends before it begins, a curve breaks the rules above, a blend time is negative or not finite, a
blend curve is unknown, or a metadata key is empty or repeated. The spans of the structures must hold pointers, so the contents of a
loaded file can't be saved again directly.

Validation
----------

``cmf::cam::ValidateFile`` checks:

* The signature, version, header size and CRC.
* That the first section is the Markers section, that the only other section, if any, is the Metadata section, and
  that the sections lie within the file in table order without overlapping.
* That all spans are aligned and lie within their section, and that the metadata keys are non-empty and unique.
* That the CMF path is not empty, and that the animation names are not empty, unique and sorted.
* That all times are finite and not negative, that no range ends before it begins and that the markers and ranges of
  each track are sorted.
* That the curves follow the rules above and that the curves of each track are sorted by name.
* That the blend times are finite and not negative, the blend curves are known and the reserved bytes are zero.

The CMF file and the animations are not checked: a CAM file with markers for an animation that is missing from the
CMF file loads, and a node playing that animation plays the rest pose with a warning, like a node whose animation is
missing from a CMF file.

Asset loaders validate CAM files with ``cmf::cam::ValidateFile`` and pass the result of ``cmf::cam::GetMarkerFile``,
which reads the file in place, to networks (see :ref:`animation-asset-loader`).
``cmf::cam::FindAnimationMarkers`` returns the markers of an animation, or null when the file has none for it,
``cmf::cam::FindCurve`` returns the curve of an animation with a name, from any of its tracks, and
``cmf::cam::GetMetadata`` returns the metadata of a file.

Versioning
----------

Changing the structures changes the format and requires a new ``FILE_VERSION``. Files of other versions are rejected.
