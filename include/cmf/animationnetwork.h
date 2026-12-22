// Copyright © 2026 CCP ehf.

#pragma once

#include "cam.h"
#include "can.h"
#include "cmf.h"
#include "utils.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cmf
{

namespace detail
{
struct CompiledNetwork;
struct LoadedNetwork;
struct LoadedNetworkFile;
struct NetworkAccess;
struct RuntimeAnimationData;
}

class AnimationNetwork;
class AnimationNetworkInstance;

/** @brief An animation prepared for the RuntimeAnimation nodes of an AnimationNetwork, see
* AnimationNetwork::PrepareRuntimeAnimation and AnimationNetworkInstance::PlayRuntimeAnimation.
*
* The animation is bound to the bones and scalar curves of the network that prepared it and can only be played on
* instances of that network while it isn't loaded again. It doesn't change after it is prepared, so it can be played on
* any number of instances at the same time, also from several threads. Instances keep a reference to the animations they
* play until these have blended out.
*
* The object points into the CMF animation and the CAM markers it was prepared from: they must stay valid as long as
* the object exists.
*/
class RuntimeAnimation
{
public:
	CARBON_MESH_EXPORT ~RuntimeAnimation();

	RuntimeAnimation( const RuntimeAnimation& ) = delete;
	RuntimeAnimation( RuntimeAnimation&& ) = delete;
	RuntimeAnimation& operator=( const RuntimeAnimation& ) = delete;
	RuntimeAnimation& operator=( RuntimeAnimation&& ) = delete;

	/** @brief Returns the name of the animation in its CMF file. */
	[[nodiscard]] CARBON_MESH_EXPORT std::string_view GetName() const;

	/** @brief Returns the duration of the animation in seconds. */
	[[nodiscard]] CARBON_MESH_EXPORT float GetDuration() const;

	/** @brief Returns true if the animation reports markers and marker ranges to the listeners of the instances that
	* play it (see AnimationNetworkInstance::AddMarkerListener). */
	[[nodiscard]] CARBON_MESH_EXPORT bool HasMarkers() const;

	/** @brief Returns how the animation fades in when it is played without an explicit blend in
	* (AnimationNetworkInstance::RuntimeAnimationSettings::blendIn): the blend in of its CAM file entry
	* (cam::AnimationMarkers::blendIn), or no blend if it was prepared without one. */
	[[nodiscard]] CARBON_MESH_EXPORT cam::BlendSettings GetBlendIn() const;

	/** @brief Returns how the animation fades out when it is played without an explicit blend out
	* (AnimationNetworkInstance::RuntimeAnimationSettings::blendOut): the blend out of its CAM file entry
	* (cam::AnimationMarkers::blendOut), or no blend if it was prepared without one. */
	[[nodiscard]] CARBON_MESH_EXPORT cam::BlendSettings GetBlendOut() const;

private:
	friend class AnimationNetwork;
	friend class AnimationNetworkInstance;

	explicit RuntimeAnimation( std::unique_ptr<detail::RuntimeAnimationData> data );

	std::unique_ptr<detail::RuntimeAnimationData> m_data;
};

/** @brief Type of an animation network node. See can::v1::NodeType for the sockets of each type. */
using AnimationNodeType = can::NodeType;

/** @brief All animation network node types in enum order. */
constexpr std::array<AnimationNodeType, can::NODE_TYPES.size()> ANIMATION_NODE_TYPES = can::NODE_TYPES;

/** @brief Type of data that flows through an animation network edge. */
using AnimationSocketType = can::SocketType;

/** @brief Role of an AnimationSample node in its sync group. See can::v1::SyncRole. */
using AnimationSyncRole = can::SyncRole;

/** @brief How a Blend1D, Blend2D, AdditiveBlend1D or AdditiveBlend2D node smooths changes of its inputs. See
* can::v1::BlendSmoothing. */
using AnimationBlendSmoothing = can::BlendSmoothing;

/** @brief How a Blend2D node blends its animations. See can::v1::Blend2DMode. */
using AnimationBlend2DMode = can::Blend2DMode;

/** @brief The pose an animation of an AdditiveBlend1D or AdditiveBlend2D node is relative to. See
* can::v1::AdditiveBasePose. */
using AnimationAdditiveBasePose = can::AdditiveBasePose;

/** @brief Ranges of the x and y axes of a Blend2D node. */
struct AnimationBlend2DRange
{
	float minX = 0.f;
	float maxX = 1.f;
	float minY = 0.f;
	float maxY = 1.f;
};

/** @brief How the sockets of an animation network node type are defined. */
enum class AnimationSocketLayout : uint8_t
{
	/** The inputs and the output are listed in AnimationNodeTypeInfo. */
	Fixed,
	/** SubgraphInput and Output nodes: like Fixed, but the socket type and name are declared by the node. */
	Interface,
	/** Switch and RandomSwitch nodes: the listed inputs followed by a configurable number of pose inputs. */
	Switch,
	/** Expression nodes: one Float input per expression input name. */
	Expression,
	/** Subgraph nodes: the sockets are the interface of the contained graph. */
	Subgraph,
	/** NetworkReference nodes: one Float input per parameter of the referenced network and a Pose output. */
	NetworkReference,
};

/** @brief How the value of a Float socket is interpreted.
*
* Float values are always stored as floats. The kind is a hint for editors, so that they can show a fitting control,
* for example a checkbox for Boolean inputs. Networks and the builder don't enforce it, and it is not stored in files.
*/
enum class AnimationValueKind : uint8_t
{
	/** Any number. */
	Number,
	/** 0 for false and 1 for true. Networks treat any value other than 0 as true. */
	Boolean,
	/** Whole numbers. Networks truncate fractional values. */
	Integer,
};

/** @brief Description of an input socket with a fixed name and type. */
struct AnimationSocketInfo
{
	/** Name of the socket. */
	const char* name = "";
	/** Type of data the socket accepts. */
	AnimationSocketType type = AnimationSocketType::Float;
	/** Constant of a Float input in a newly created node. */
	float defaultValue = 0.f;
	/** Kind of value of a Float input. */
	AnimationValueKind valueKind = AnimationValueKind::Number;
};

/** @brief Description of an animation network node type, for example for listing node types in an editor. */
struct AnimationNodeTypeInfo
{
	/** Name of the node type. */
	const char* name = "";
	/** How the sockets of the node type are defined. */
	AnimationSocketLayout layout = AnimationSocketLayout::Fixed;
	/** Fixed inputs; for the Switch layout, the inputs preceding the pose inputs. */
	const AnimationSocketInfo* inputs = nullptr;
	/** Number of entries in inputs. */
	uint32_t inputCount = 0;
	/** True if the node type has an output socket. Subgraph sockets come from their graph. */
	bool hasOutput = true;
	/** Type of the output socket. */
	AnimationSocketType outputType = AnimationSocketType::Pose;
	/** Name of the output socket, empty if the node declares it. */
	const char* outputName = "";
	/** True if nodes of the type have settings (see AnimationNodeSettings). Subgraph nodes have a graph instead. */
	bool hasSettings = false;
};

/** @brief Returns the description of a node type. The type must be defined (see can::IsDefinedNodeType). */
[[nodiscard]] CARBON_MESH_EXPORT AnimationNodeTypeInfo GetAnimationNodeTypeInfo( AnimationNodeType type );

/** @brief Returns the weights a Blend1D node gives its animations at an x value, for example to show them in an editor.
*
* An animation has weight 1 at its position, and its weight falls linearly to 0 at the positions of its neighbors.
* Below the smallest position the animation there has weight 1, and above the largest position the animation there.
* @param positions Positions of the animations, in any order. Positions must be unique.
* @param x Value of the x input.
* @return One weight per position, in the order of positions; the weights add up to 1, unless positions is empty.
*/
[[nodiscard]] CARBON_MESH_EXPORT std::vector<float> GetBlend1DWeights( const std::vector<float>& positions, float x );

/** @brief Returns the factor a Blend1D node with speed extrapolation multiplies the playback speed by at an x value.
*
* The factor is x / maxX above maxX, x / minX below minX and 1 in between. It is never negative, and a bound of 0
* disables the extrapolation on its side.
*/
[[nodiscard]] CARBON_MESH_EXPORT float GetBlend1DSpeedScale( float x, float minX, float maxX );

/** @brief Returns the weights a Blend2D node gives its animations at a point, for example to show them in an editor.
*
* The positions are scaled by the ranges to [0, 1] on both axes and triangulated (see can::v1::Blend2DMode). Inside a
* triangle its corners have the barycentric coordinates of the point as weights; outside all triangles the closest
* point of the triangles is used. Positions on a line are blended along the line.
* @param positions Positions of the animations, in any order. Positions must be unique.
* @param x Value of the x input.
* @param y Value of the y input.
* @param range Ranges of the node; they must not be empty.
* @return One weight per position, in the order of positions; the weights add up to 1, unless positions is empty.
*/
[[nodiscard]] CARBON_MESH_EXPORT std::vector<float> GetBlend2DWeights( const std::vector<Vector2>& positions, float x, float y, const AnimationBlend2DRange& range );

/** @brief Returns the triangles a Blend2D node blends its animations in, as indices of positions, for example to draw
* them in an editor. Empty if the positions lie on a line or there are fewer than three. See GetBlend2DWeights. */
[[nodiscard]] CARBON_MESH_EXPORT std::vector<std::array<uint32_t, 3>> GetBlend2DTriangles( const std::vector<Vector2>& positions, const AnimationBlend2DRange& range );

/** @brief Resolves asset paths referenced by an animation network to loaded data: CMF files with skeletons and
* animations, CAM files with the markers of animations, and CAN files with the networks referenced by NetworkReference
* nodes.
*
* Animation asset paths with the extension ".cam" (in any case) are CAM files. The network requests them with
* RequestLoadCam and then requests the CMF file they reference with RequestLoadCmf; the node plays the animation the CAM
* file names.
*
* Threading contract: networks call the request and release functions from a single thread, and the loader must invoke
* the onLoaded callbacks on that same thread. A callback may be invoked before the request returns (for example, when
* the asset is already cached) or at any later time. Because of this contract networks don't use any synchronization.
*
* The loader owns the loaded data. Data passed to a callback must stay valid until the matching release function is
* called for the path. The loader must outlive all networks that use it.
*/
class AnimationAssetLoader
{
public:
	/** Callback receiving the loaded data, or nullptr if loading failed. */
	using CmfCallback = std::function<void( const cmf::Data* )>;
	/** Callback receiving the networks of a loaded CAN file, or nullptr if loading failed. The loader validates the
	* file with can::ValidateFile before passing its networks (see can::GetNetworks). */
	using NetworkCallback = std::function<void( const can::Networks* )>;
	/** Callback receiving the contents of a loaded CAM file, or nullptr if loading failed. The loader validates the
	* file with cam::ValidateFile before passing its contents (see cam::GetMarkerFile). */
	using CamCallback = std::function<void( const cam::MarkerFile* )>;

	AnimationAssetLoader() = default;
	AnimationAssetLoader( const AnimationAssetLoader& ) = default;
	AnimationAssetLoader( AnimationAssetLoader&& ) = default;
	AnimationAssetLoader& operator=( const AnimationAssetLoader& ) = default;
	AnimationAssetLoader& operator=( AnimationAssetLoader&& ) = default;
	virtual ~AnimationAssetLoader() = default;

	/** @brief Starts loading a CMF file.
	* @param path Asset path; it does not have to be a file system path.
	* @param onLoaded Callback invoked exactly once on the calling thread, possibly before this function returns.
	*/
	virtual void RequestLoadCmf( std::string_view path, CmfCallback onLoaded ) = 0;

	/** @brief Tells the loader that the network no longer needs the asset requested with RequestLoadCmf.
	* ReleaseCmf is called once for every RequestLoadCmf, also when loading is still in progress or failed.
	* @param path Asset path previously passed to RequestLoadCmf.
	*/
	virtual void ReleaseCmf( std::string_view path ) = 0;

	/** @brief Starts loading a CAN file referenced by a NetworkReference node.
	*
	* The default implementation reports a failure, so loaders that don't support network references play the rest
	* pose for them. The loader must validate the file (see can::ValidateFile); the network uses the data as given.
	* @param path Asset path; it does not have to be a file system path.
	* @param onLoaded Callback invoked exactly once on the calling thread, possibly before this function returns.
	*/
	virtual void RequestLoadNetwork( std::string_view path, NetworkCallback onLoaded ) // NOLINT(performance-unnecessary-value-param): the signature is defined by the interface
	{
		// The defaults are inline: with an out-of-line virtual function, Clang and GCC emit the vtable and type info
		// only in the library, which doesn't export them, so loaders in other modules would fail to link
		static_cast<void>( path );
		onLoaded( nullptr );
	}

	/** @brief Tells the loader that the network no longer needs the file requested with RequestLoadNetwork.
	* ReleaseNetwork is called once for every RequestLoadNetwork, also when loading is still in progress or failed.
	* The default implementation does nothing.
	* @param path Asset path previously passed to RequestLoadNetwork.
	*/
	virtual void ReleaseNetwork( std::string_view path )
	{
		static_cast<void>( path );
	}

	/** @brief Starts loading a CAM file referenced as the animation of an AnimationSample node or a blend space entry.
	*
	* The default implementation reports a failure, so loaders that don't support markers play the rest pose for such
	* animations. The loader must validate the file (see cam::ValidateFile); the network uses the data as given.
	* @param path Asset path; it does not have to be a file system path.
	* @param onLoaded Callback invoked exactly once on the calling thread, possibly before this function returns.
	*/
	virtual void RequestLoadCam( std::string_view path, CamCallback onLoaded ) // NOLINT(performance-unnecessary-value-param): the signature is defined by the interface
	{
		static_cast<void>( path );
		onLoaded( nullptr );
	}

	/** @brief Tells the loader that the network no longer needs the file requested with RequestLoadCam.
	* ReleaseCam is called once for every RequestLoadCam, also when loading is still in progress or failed.
	* The default implementation does nothing.
	* @param path Asset path previously passed to RequestLoadCam.
	*/
	virtual void ReleaseCam( std::string_view path )
	{
		static_cast<void>( path );
	}
};

namespace can
{
/** @brief Checks that the contents of a CAN file are well formed: header, sections, CRC, span bounds, metadata,
* embedded data, all indices, socket types and cycles. References to external networks are not followed.
*
* Loaders call it before passing the networks of a CAN file to AnimationAssetLoader::NetworkCallback. The data must be
* aligned to 8 bytes.
*/
[[nodiscard]] CARBON_MESH_EXPORT ValidationResult ValidateFile( const void* data, size_t size );

/** @brief Returns the networks of a CAN file that passed ValidateFile. The networks are read in place, so the file
* contents must stay valid while they are used. */
[[nodiscard]] CARBON_MESH_EXPORT const Networks& GetNetworks( const void* file );
}

/** @brief A read-only animation network loaded from a CAN file.
*
* The network keeps the file buffer and reads the network description (can::v1::NetworkData) in place, so loading
* does not allocate memory per node. Networks are created and edited with AnimationNetworkBuilder, which saves them
* in the CAN format.
*
* External assets are loaded through the AnimationAssetLoader passed to the constructor; embedded assets are read
* from the file. Networks referenced by NetworkReference nodes are loaded the same way, together with their own
* assets. Loading may complete asynchronously; IsReady returns true once all assets are loaded and the network has no
* errors. The network does not evaluate itself: create an AnimationNetworkInstance per animated
* object for that.
*/
class AnimationNetwork
{
public:
	/** @brief Creates an empty network. The loader must outlive the network. */
	CARBON_MESH_EXPORT explicit AnimationNetwork( AnimationAssetLoader& loader );
	CARBON_MESH_EXPORT ~AnimationNetwork();

	AnimationNetwork( const AnimationNetwork& ) = delete;
	AnimationNetwork( AnimationNetwork&& ) = delete;
	AnimationNetwork& operator=( const AnimationNetwork& ) = delete;
	AnimationNetwork& operator=( AnimationNetwork&& ) = delete;

	/** @brief Loads the network from the contents of a CAN file and starts loading its external assets.
	* The network takes ownership of the buffer. A previously loaded network is unloaded first.
	* @return An error if the file is malformed; the network is empty in that case.
	*/
	CARBON_MESH_EXPORT ValidationResult Load( std::vector<uint8_t> file );

	/** @brief Returns the description of the root network of the file, or nullptr if no network is loaded. */
	[[nodiscard]] CARBON_MESH_EXPORT const can::NetworkData* GetData() const;

	/** @brief Returns the metadata stored in the file, or nullptr if no network is loaded or the file has no
	* metadata. */
	[[nodiscard]] CARBON_MESH_EXPORT const cmf::Metadata* GetMetadata() const;

	/** @brief Returns the loaded data of an external CMF asset in can::NetworkData::assets of the root network, or
	* nullptr if it isn't loaded or is a CAN file. */
	[[nodiscard]] CARBON_MESH_EXPORT const cmf::Data* GetAssetData( uint32_t assetIndex ) const;

	/** @brief Returns the contents of an external CAM asset in can::NetworkData::assets of the root network, or nullptr
	* if it isn't loaded or isn't a CAM file. GetAssetData returns the CMF file the CAM file references, and
	* cam::FindAnimationMarkers the markers of one of its animations. */
	[[nodiscard]] CARBON_MESH_EXPORT const cam::MarkerFile* GetAssetMarkers( uint32_t assetIndex ) const;

	/** @brief Returns the skeleton:the embedded one, or the external one if it is loaded and found. Returns nullptr
	* otherwise. Networks without a skeleton are valid; they only animate scalar curves. */
	[[nodiscard]] CARBON_MESH_EXPORT const Skeleton* GetSkeleton() const;

	/** @brief Returns the number of scalar curves the network animates, or 0 if the network isn't ready.
	*
	* The scalar curves are the targets of the MorphTarget and Other channels with one value per key (see
	* cmf::AnimationChannelTargetType) of all animations of the network and of the networks it references, whether their
	* nodes contribute to the output or not. A scalar curve is identified by its type and name: a MorphTarget and an
	* Other channel with the same target are different scalar curves. MorphTarget curves are blend shape weights; Other
	* curves are any other values the animations carry. Poses hold one value per scalar curve in addition to the bone
	* transforms (see AnimationNetworkInstance::GetScalarCurveValues). Instances can have more scalar curves, added by
	* the runtime animations they play (see PrepareRuntimeAnimation).
	*/
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetScalarCurveCount() const;

	/** @brief Returns the name of a scalar curve the network animates, or an empty string if the index is out of range.
	* Scalar curves are sorted by type (the MorphTarget curves first) and then by name, so the index of a scalar curve
	* doesn't depend on the order of nodes or animation channels. Match the names of the MorphTarget curves to the
	* morph targets of meshes (cmf::MorphTarget::name) once, not every frame. The string is valid until the network is
	* loaded again or destroyed. */
	[[nodiscard]] CARBON_MESH_EXPORT std::string_view GetScalarCurveName( uint32_t index ) const;

	/** @brief Returns the type of a scalar curve the network animates: AnimationChannelTargetType::MorphTarget for
	* blend shape weights, AnimationChannelTargetType::Other for other values. Returns Other if the index is out of
	* range. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationChannelTargetType GetScalarCurveType( uint32_t index ) const;

	/** @brief Returns the number of signals the network reacts to, or 0 if the network isn't ready.
	*
	* The signals are those of the network (can::NetworkData::signals) followed by the signals with other names of the
	* networks played by its NetworkReference nodes, directly or through other referenced networks. A signal triggered
	* on an instance (see AnimationNetworkInstance::TriggerSignal) reaches every network that declares a signal with its
	* name. Instances number signals the same way.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetSignalCount() const;

	/** @brief Returns the name of a signal, or an empty string if the index is out of range. The string is valid until
	* the network is loaded again or destroyed. */
	[[nodiscard]] CARBON_MESH_EXPORT std::string_view GetSignalName( uint32_t index ) const;

	/** @brief Returns the number of arguments of a signal, or 0 if the index is out of range. When several networks
	* declare the signal, the arguments are those of the first declaration (the network itself before the networks it
	* references); the arguments are passed to all of them by position. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetSignalArgumentCount( uint32_t index ) const;

	/** @brief Returns the name of an argument of a signal, or an empty string if an index is out of range. The string
	* is valid like the one of GetSignalName. */
	[[nodiscard]] CARBON_MESH_EXPORT std::string_view GetSignalArgumentName( uint32_t index, uint32_t argument ) const;

	/** @brief Returns the animation sampled by an AnimationSample node of the root network: the embedded one, or the
	* external one if its asset is loaded and the animation is found. Returns nullptr otherwise. For a CAM asset, the
	* animation is looked up in the CMF file the CAM file references. */
	[[nodiscard]] CARBON_MESH_EXPORT const Animation* GetAnimation( const can::AnimationSampleNode& node ) const;

	/** @brief Prepares an animation to be played on the RuntimeAnimation nodes of instances of the network (see
	* AnimationNetworkInstance::PlayRuntimeAnimation).
	*
	* Matches the channels of the animation to the bones of the network skeleton and to the scalar curves the network
	* animates by name and type; channels of other bones are ignored. Scalar curves the network doesn't animate are added
	* to the instances that play the animation, after the scalar curves of the network (see
	* AnimationNetworkInstance::GetScalarCurveName). Prepare an animation once and play it as often as needed: preparing
	* allocates memory and compares names, playing compares only the names of the scalar curves the network doesn't
	* animate. The result is valid until the network is loaded again.
	* @param animation Animation to prepare. It must stay valid as long as the result exists.
	* @param markers Optional CAM file with the markers and curves of the animation, found by the name of the animation.
	* It must stay valid as long as the result exists. Without markers for the animation, it is played without markers.
	* Its curves are scalar curves of type AnimationChannelTargetType::Other, and they replace the Other channels of the
	* animation with the same names.
	* @param warnings Optional; receives descriptions of the problems found, such as a CAM file without markers for the
	* animation, and why preparing failed.
	* @return The prepared animation, or nullptr if the network isn't ready or the animation animates no bone of the
	* network and no scalar curve.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT std::shared_ptr<const RuntimeAnimation> PrepareRuntimeAnimation( const Animation& animation, const cam::MarkerFile* markers = nullptr, std::vector<std::string>* warnings = nullptr ) const;

	/** @brief Returns true if some assets are still loading. */
	[[nodiscard]] CARBON_MESH_EXPORT bool HasPendingAssets() const;

	/** @brief Returns descriptions of all problems that prevent the network from being evaluated. Assets that are
	* still loading are not reported as errors. */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<std::string> GetErrors() const;

	/** @brief Returns descriptions of problems the network works around when it is evaluated: animations that are
	* not set, failed to load or are missing play the rest pose, missing bone masks weight all bones fully and weights
	* of unknown bones are ignored. Referenced networks that are not set, failed to load or have errors play the rest
	* pose; their problems are reported as warnings of the NetworkReference node. */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<std::string> GetWarnings() const;

	/** @brief Returns true if a network is loaded, all its assets are loaded and it has no errors (it may have
	* warnings), so that
	* AnimationNetworkInstance objects can be created. The network is prepared for evaluation when it becomes ready. */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsReady() const;

private:
	struct Problems;

	friend class AnimationNetworkInstance;
	friend struct detail::NetworkAccess;

	void Unload();
	void CompileIfReady();
	void AddFileNetworks( uint32_t fileIndex, const can::Networks& networks );
	void RequestAssets( uint32_t networkIndex );
	void OnAssetLoaded( uint32_t loadId, uint32_t networkIndex, uint32_t assetIndex, const cmf::Data* data );
	void OnMarkersLoaded( uint32_t loadId, uint32_t networkIndex, uint32_t assetIndex, const cam::MarkerFile* markers );
	void RequestCmf( uint32_t networkIndex, uint32_t assetIndex, std::string_view path );
	void OnNetworkLoaded( uint32_t loadId, uint32_t fileIndex, const can::Networks* networks );
	[[nodiscard]] const cmf::Data* GetAssetData( uint32_t networkIndex, uint32_t assetIndex ) const;
	[[nodiscard]] const cam::MarkerFile* GetAssetMarkers( uint32_t networkIndex, uint32_t assetIndex ) const;
	[[nodiscard]] const Animation* GetAnimation( uint32_t networkIndex, uint32_t assetIndex, uint32_t embeddedAnimation, std::string_view animationName ) const;
	[[nodiscard]] uint32_t GetReferencedNetwork( uint32_t networkIndex, const can::NetworkReferenceNode& node ) const;
	[[nodiscard]] std::string GetReferencedNetworkName( uint32_t networkIndex, const can::NetworkReferenceNode& node ) const;
	[[nodiscard]] bool IsPlayable( uint32_t networkIndex ) const;
	void CollectProblems( std::vector<std::string>* errors, std::vector<std::string>* warnings ) const;
	void CollectNetworkProblems( uint32_t networkIndex, std::vector<uint32_t>& stack, Problems& problems ) const;
	void ValidateNode( uint32_t networkIndex, const can::Graph& graph, uint32_t nodeIndex, const std::string& prefix, std::vector<uint32_t>& stack, Problems& problems ) const;
	void ValidateAnimationReference( uint32_t networkIndex, uint32_t assetIndex, uint32_t embeddedAnimation, std::string_view animationName, const std::string& prefix, std::vector<std::string>& warnings ) const;
	void ValidateBlendSpace( uint32_t networkIndex, const can::Graph& graph, const can::Node& node, const std::string& prefix, Problems& problems ) const;
	void ValidateNetworkReference( uint32_t networkIndex, const can::Graph& graph, uint32_t nodeIndex, const std::string& prefix, std::vector<uint32_t>& stack, Problems& problems ) const;

	AnimationAssetLoader* m_loader = nullptr;
	/** Expires when the network is destroyed, so that late loader callbacks are ignored. */
	std::shared_ptr<bool> m_aliveToken;
	/** Identifies the current Load call, so that callbacks for a previously loaded file are ignored. */
	uint32_t m_loadId = 0;
	/** Nonzero while assets are requested, so that callbacks invoked during the requests don't compile the network
	* before all requests are made. */
	uint32_t m_requestDepth = 0;
	std::vector<uint8_t> m_file;
	const can::NetworkData* m_data = nullptr;
	/** The networks of the loaded file (the root network first) followed by the networks of the referenced files. */
	std::vector<detail::LoadedNetwork> m_networks;
	/** The loaded file followed by the referenced CAN files, each path once. */
	std::vector<detail::LoadedNetworkFile> m_files;
	/** Evaluation data shared by all instances; created when the network becomes ready. */
	std::unique_ptr<detail::CompiledNetwork> m_compiled;
	/** Problems found while preparing the network for evaluation. */
	std::vector<std::string> m_compileErrors;
};

}
