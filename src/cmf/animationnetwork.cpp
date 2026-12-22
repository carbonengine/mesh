// Copyright © 2026 CCP ehf.

#include "cmf/animationnetwork.h"

#include "animationnetworkcompiled.h"
#include "animationnetworkformat.h"
#include "cmf/animationmarkers.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <string_view>
#include <type_traits>

namespace cmf
{
namespace
{

std::string GetNodeLabel( uint32_t graphIndex, uint32_t nodeIndex, const can::Node& node )
{
	std::string label = "graph " + std::to_string( graphIndex ) + ": " + detail::GetNodeTypeName( node.type ) + " #" + std::to_string( nodeIndex );
	if( !node.name.empty() )
	{
		label += " '" + ToStdString( node.name ) + "'";
	}
	return label + ": ";
}

bool IsInputConnected( const can::Graph& graph, uint32_t node, uint32_t socket )
{
	return std::any_of( graph.edges.begin(), graph.edges.end(), [node, socket]( const can::Edge& edge ) { return edge.to.node == node && edge.to.socket == socket; } );
}

void ValidateRandomSwitch( const can::RandomSwitchNode& node, const std::string& prefix, std::vector<std::string>& errors )
{
	if( node.weights.empty() )
	{
		return;
	}
	if( node.weights.size() != node.poseInputCount )
	{
		errors.push_back( prefix + "number of random weights doesn't match the number of pose inputs" );
	}
	else if( std::accumulate( node.weights.begin(), node.weights.end(), 0.f ) <= 0.f )
	{
		errors.push_back( prefix + "random weights must not all be zero" );
	}
}

void ValidateBoneMask( const can::NamedBoneWeightsNode& node, const Skeleton* skeleton, const std::string& prefix, std::vector<std::string>& warnings )
{
	if( node.maskName.empty() )
	{
		warnings.push_back( prefix + "no bone mask is set" );
	}
	else if( skeleton && !detail::FindBoneMask( *skeleton, ToStdStringView( node.maskName ) ) )
	{
		warnings.push_back( prefix + "bone mask '" + ToStdString( node.maskName ) + "' not found in the skeleton" );
	}
}

void ValidateBoneWeights( const can::BoneWeightsNode& node, const Skeleton* skeleton, const std::string& prefix, std::vector<std::string>& warnings )
{
	for( const auto& weight : node.weights )
	{
		if( skeleton && detail::FindBone( *skeleton, ToStdStringView( weight.bone ) ) == can::NO_INDEX )
		{
			warnings.push_back( prefix + "bone '" + ToStdString( weight.bone ) + "' not found in the skeleton" );
		}
	}
}

enum class AssetUse : uint8_t
{
	Unused,
	Cmf,
	/** A CAM file, loaded together with the CMF file it references. */
	Cam,
	Network,
};

bool IsCamAsset( const can::NetworkData& data, uint32_t assetIndex )
{
	return detail::IsCamPath( ToStdStringView( data.assets[assetIndex].path ) );
}

// Marks the asset of an animation as a CMF or CAM file
void MarkAnimationAsset( const can::NetworkData& data, uint32_t assetIndex, std::vector<AssetUse>& uses )
{
	if( assetIndex != can::NO_INDEX )
	{
		uses[assetIndex] = IsCamAsset( data, assetIndex ) ? AssetUse::Cam : AssetUse::Cmf;
	}
}

// Marks the assets of the animations of blend space nodes as CMF or CAM files
template <typename Node>
void MarkBlendSpaceAssets( const can::NetworkData& data, const Span<Node>& nodes, std::vector<AssetUse>& uses )
{
	for( const auto& blend : nodes )
	{
		for( const auto& entry : blend.entries )
		{
			MarkAnimationAsset( data, entry.assetIndex, uses );
		}
	}
}

// Returns the settings of a Blend1D or AdditiveBlend1D node checked by detail::ValidateBlend1DSettings
template <typename Node>
detail::Blend1DValues GetBlend1DValues( const Node& node )
{
	detail::Blend1DValues values;
	values.minX = node.minX;
	values.maxX = node.maxX;
	values.smoothingTime = node.smoothingTime;
	values.extrapolateSpeed = ( node.flags & can::BLEND_1D_EXTRAPOLATE_SPEED ) != 0;
	for( const auto& entry : node.entries )
	{
		values.positions.push_back( entry.x );
	}
	return values;
}

// Returns the settings of a Blend2D or AdditiveBlend2D node checked by detail::ValidateBlend2DSettings
template <typename Node>
detail::Blend2DValues GetBlend2DValues( const Node& node )
{
	detail::Blend2DValues values;
	values.minX = node.minX;
	values.maxX = node.maxX;
	values.minY = node.minY;
	values.maxY = node.maxY;
	values.smoothingTimeX = node.smoothingTimeX;
	values.smoothingTimeY = node.smoothingTimeY;
	values.extrapolateSpeed = ( node.flags & can::BLEND_2D_EXTRAPOLATE_SPEED ) != 0;
	for( const auto& entry : node.entries )
	{
		values.positions.push_back( { entry.x, entry.y } );
	}
	return values;
}

// Returns how the nodes of a network use each of its assets; the skeleton asset is only used by the root network
std::vector<AssetUse> GetAssetUses( const can::NetworkData& data, bool root )
{
	std::vector<AssetUse> uses( data.assets.size(), AssetUse::Unused );
	// A CAM file can't hold the skeleton, which is reported as an error
	if( root && data.skeletonAsset != can::NO_INDEX && !IsCamAsset( data, data.skeletonAsset ) )
	{
		uses[data.skeletonAsset] = AssetUse::Cmf;
	}
	for( const auto& graph : data.graphs )
	{
		for( const auto& sample : graph.animationSampleNodes )
		{
			MarkAnimationAsset( data, sample.assetIndex, uses );
		}
		MarkBlendSpaceAssets( data, graph.blend1DNodes, uses );
		MarkBlendSpaceAssets( data, graph.blend2DNodes, uses );
		MarkBlendSpaceAssets( data, graph.additiveBlend1DNodes, uses );
		MarkBlendSpaceAssets( data, graph.additiveBlend2DNodes, uses );
		for( const auto& reference : graph.networkReferenceNodes )
		{
			if( reference.assetIndex != can::NO_INDEX )
			{
				uses[reference.assetIndex] = AssetUse::Network;
			}
		}
	}
	return uses;
}

// Path and name of the skeleton a network references; the path is empty for an embedded skeleton
std::pair<std::string_view, std::string_view> GetSkeletonReference( const can::NetworkData& data )
{
	const auto path = data.skeletonAsset == can::NO_INDEX ? std::string_view() : ToStdStringView( data.assets[data.skeletonAsset].path );
	return { path, ToStdStringView( data.skeletonName ) };
}

// Returns true if a referenced network can be evaluated with the skeleton of the root network. A network without a
// skeleton only animates scalar curves, so it can be evaluated with any skeleton.
bool IsSameSkeleton( const can::NetworkData& a, const can::NetworkData& b )
{
	if( b.skeletonAsset == can::NO_INDEX && b.skeleton.empty() )
	{
		return true;
	}
	const auto [pathA, nameA] = GetSkeletonReference( a );
	const auto [pathB, nameB] = GetSkeletonReference( b );
	// An embedded skeleton is only known by name
	return nameA == nameB && ( pathA.empty() || pathB.empty() || pathA == pathB );
}

bool HasParameter( const can::NetworkData& data, std::string_view name )
{
	return std::any_of( data.parameters.begin(), data.parameters.end(), [name]( const can::Parameter& parameter ) { return ToStdStringView( parameter.name ) == name; } );
}

void ValidateStateMachine( const can::NetworkData& data, const can::StateMachineNode& node, const std::string& prefix, std::vector<std::string>& errors )
{
	if( node.states.empty() )
	{
		errors.push_back( prefix + "the state machine has no states" );
		return;
	}
	for( uint32_t state = 0; state < node.states.size(); ++state )
	{
		if( data.graphs[node.states[state].graphIndex].interfaceOutputs.empty() )
		{
			errors.push_back( prefix + "state #" + std::to_string( state ) + " '" + ToStdString( node.states[state].name ) + "' has no Output node" );
		}
	}
	for( uint32_t i = 0; i < node.transitions.size(); ++i )
	{
		const auto& transition = node.transitions[i];
		if( transition.condition == can::TransitionCondition::Expression && transition.expression.empty() )
		{
			errors.push_back( prefix + "transition " + std::to_string( i ) + ": no expression is set" );
		}
	}
}
}

namespace
{
/** Problems found while validating a network and the networks it references. */
struct Problems
{
	std::vector<std::string> errors;
	std::vector<std::string> warnings;
	/** Description of a cycle of network references, if one was found. */
	std::string cycle;
	/** AnimationSample nodes with a sync group, including the nodes of played referenced networks. */
	std::vector<detail::SyncGroupMember> syncMembers;
};
}

/** Implementation of AnimationNetwork: the loaded file, the loading state of its assets and referenced networks, and
* the evaluation data shared by all instances. */
class AnimationNetwork::Impl
{
public:
	Impl( const AnimationNetwork& owner, AnimationAssetLoader& loader );
	~Impl();

	Impl( const Impl& ) = delete;
	Impl( Impl&& ) = delete;
	Impl& operator=( const Impl& ) = delete;
	Impl& operator=( Impl&& ) = delete;

	ValidationResult Load( std::vector<uint8_t> file );
	[[nodiscard]] const can::NetworkData* GetData() const;
	[[nodiscard]] const cmf::Metadata* GetMetadata() const;
	[[nodiscard]] const cmf::Data* GetAssetData( uint32_t assetIndex ) const;
	[[nodiscard]] const cmf::Data* GetAssetData( uint32_t networkIndex, uint32_t assetIndex ) const;
	[[nodiscard]] const cam::MarkerFile* GetAssetMarkers( uint32_t assetIndex ) const;
	[[nodiscard]] const cam::MarkerFile* GetAssetMarkers( uint32_t networkIndex, uint32_t assetIndex ) const;
	[[nodiscard]] const Skeleton* GetSkeleton() const;
	[[nodiscard]] uint32_t GetScalarCurveCount() const;
	[[nodiscard]] std::string_view GetScalarCurveName( uint32_t index ) const;
	[[nodiscard]] AnimationChannelTargetType GetScalarCurveType( uint32_t index ) const;
	[[nodiscard]] uint32_t GetSignalCount() const;
	[[nodiscard]] std::string_view GetSignalName( uint32_t index ) const;
	[[nodiscard]] uint32_t GetSignalArgumentCount( uint32_t index ) const;
	[[nodiscard]] std::string_view GetSignalArgumentName( uint32_t index, uint32_t argument ) const;
	[[nodiscard]] const Animation* GetAnimation( const can::AnimationSampleNode& node ) const;
	[[nodiscard]] const Animation* GetAnimation( uint32_t networkIndex, uint32_t assetIndex, uint32_t embeddedAnimation, std::string_view animationName ) const;
	[[nodiscard]] bool HasPendingAssets() const;
	[[nodiscard]] std::vector<std::string> GetErrors() const;
	[[nodiscard]] std::vector<std::string> GetWarnings() const;
	[[nodiscard]] bool IsReady() const;

	/** Returns the description of a loaded network; 0 is the root network. */
	[[nodiscard]] const can::NetworkData& GetNetworkData( uint32_t networkIndex ) const;
	[[nodiscard]] uint32_t GetReferencedNetwork( uint32_t networkIndex, const can::NetworkReferenceNode& node ) const;
	[[nodiscard]] bool IsPlayable( uint32_t networkIndex ) const;
	/** Returns the evaluation data, or nullptr if the network isn't ready. */
	[[nodiscard]] const detail::CompiledNetwork* GetCompiled() const;
	/** Returns the identifier of the current Load call. */
	[[nodiscard]] uint32_t GetLoadId() const;

private:
	void Unload();
	void CompileIfReady();
	void AddFileNetworks( uint32_t fileIndex, const can::Networks& networks );
	void RequestAssets( uint32_t networkIndex );
	void OnAssetLoaded( uint32_t loadId, uint32_t networkIndex, uint32_t assetIndex, const cmf::Data* data );
	void OnMarkersLoaded( uint32_t loadId, uint32_t networkIndex, uint32_t assetIndex, const cam::MarkerFile* markers );
	void RequestCmf( uint32_t networkIndex, uint32_t assetIndex, std::string_view path );
	void OnNetworkLoaded( uint32_t loadId, uint32_t fileIndex, const can::Networks* networks );
	[[nodiscard]] std::string GetReferencedNetworkName( uint32_t networkIndex, const can::NetworkReferenceNode& node ) const;
	void CollectProblems( std::vector<std::string>* errors, std::vector<std::string>* warnings ) const;
	void CollectNetworkProblems( uint32_t networkIndex, std::vector<uint32_t>& stack, Problems& problems ) const;
	void ValidateNode( uint32_t networkIndex, const can::Graph& graph, uint32_t nodeIndex, const std::string& prefix, std::vector<uint32_t>& stack, Problems& problems ) const;
	void ValidateAnimationReference( uint32_t networkIndex, uint32_t assetIndex, uint32_t embeddedAnimation, std::string_view animationName, const std::string& prefix, std::vector<std::string>& warnings ) const;
	void ValidateBlendSpace( uint32_t networkIndex, const can::Graph& graph, const can::Node& node, const std::string& prefix, Problems& problems ) const;
	void ValidateNetworkReference( uint32_t networkIndex, const can::Graph& graph, uint32_t nodeIndex, const std::string& prefix, std::vector<uint32_t>& stack, Problems& problems ) const;

	/** The network this implements; the compiler reads the loaded networks through it. */
	const AnimationNetwork* m_owner = nullptr;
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

AnimationNetwork::Impl::Impl( const AnimationNetwork& owner, AnimationAssetLoader& loader ) :
	m_owner( &owner ),
	m_loader( &loader ),
	m_aliveToken( std::make_shared<bool>( true ) )
{
}

AnimationNetwork::Impl::~Impl()
{
	Unload();
}

ValidationResult AnimationNetwork::Impl::Load( std::vector<uint8_t> file )
{
	Unload();
	auto result = detail::ValidateCanFile( file.data(), file.size() );
	if( !result )
	{
		return result;
	}
	m_file = std::move( file );
	m_data = &detail::GetNetworkData( m_file.data() );
	++m_loadId;
	m_files.push_back( { {}, detail::LoadState::Loaded, can::NO_INDEX } );
	++m_requestDepth;
	AddFileNetworks( 0, detail::GetNetworks( m_file.data() ) );
	--m_requestDepth;
	CompileIfReady();
	return result;
}

void AnimationNetwork::Impl::AddFileNetworks( uint32_t fileIndex, const can::Networks& networks )
{
	const auto first = static_cast<uint32_t>( m_networks.size() );
	m_files[fileIndex].firstNetwork = first;
	for( const auto& data : networks.networks )
	{
		detail::LoadedNetwork network;
		network.data = &data;
		network.file = fileIndex;
		network.assetData.assign( data.assets.size(), nullptr );
		network.assetStates.assign( data.assets.size(), detail::LoadState::Unused );
		network.assetMarkers.assign( data.assets.size(), nullptr );
		network.assetFiles.assign( data.assets.size(), can::NO_INDEX );
		m_networks.push_back( std::move( network ) );
	}
	// All networks of the file are added before their assets are requested, because callbacks may run during the
	// requests
	// Callbacks may add the networks of other files while the assets are requested
	const auto end = first + static_cast<uint32_t>( networks.networks.size() );
	for( auto i = first; i < end; ++i )
	{
		RequestAssets( i );
	}
}

void AnimationNetwork::Impl::RequestAssets( uint32_t networkIndex )
{
	const auto& data = *m_networks[networkIndex].data;
	const auto assetCount = static_cast<uint32_t>( data.assets.size() );
	// The skeleton is only loaded for the root network; referenced networks are evaluated with its skeleton
	const auto uses = GetAssetUses( data, networkIndex == 0 );
	for( uint32_t i = 0; i < assetCount; ++i )
	{
		if( uses[i] == AssetUse::Cmf || uses[i] == AssetUse::Cam )
		{
			m_networks[networkIndex].assetStates[i] = detail::LoadState::Pending;
		}
	}
	const auto loadId = m_loadId;
	for( uint32_t i = 0; i < assetCount; ++i )
	{
		const auto path = ToStdStringView( data.assets[i].path );
		std::weak_ptr<bool> alive = m_aliveToken;
		if( uses[i] == AssetUse::Network )
		{
			const auto existing = std::find_if( m_files.begin(), m_files.end(), [path]( const detail::LoadedNetworkFile& file ) { return file.path == path; } );
			if( existing != m_files.end() )
			{
				m_networks[networkIndex].assetFiles[i] = static_cast<uint32_t>( existing - m_files.begin() );
				continue;
			}
			const auto fileIndex = static_cast<uint32_t>( m_files.size() );
			m_files.push_back( { std::string( path ), detail::LoadState::Pending, can::NO_INDEX } );
			m_networks[networkIndex].assetFiles[i] = fileIndex;
			// The callback may run before RequestLoadNetwork returns
			m_loader->RequestLoadNetwork( path, [this, alive = std::move( alive ), loadId, fileIndex]( const can::Networks* networks ) {
				if( !alive.expired() )
				{
					OnNetworkLoaded( loadId, fileIndex, networks );
				}
			} );
		}
		else if( uses[i] == AssetUse::Cam )
		{
			// The callback may run before RequestLoadCam returns
			m_loader->RequestLoadCam( path, [this, alive = std::move( alive ), loadId, networkIndex, i]( const cam::MarkerFile* markers ) {
				if( !alive.expired() )
				{
					OnMarkersLoaded( loadId, networkIndex, i, markers );
				}
			} );
		}
		else if( uses[i] == AssetUse::Cmf )
		{
			RequestCmf( networkIndex, i, path );
		}
	}
}

void AnimationNetwork::Impl::RequestCmf( uint32_t networkIndex, uint32_t assetIndex, std::string_view path )
{
	std::weak_ptr<bool> alive = m_aliveToken;
	const auto loadId = m_loadId;
	// The callback may run before RequestLoadCmf returns
	m_loader->RequestLoadCmf( path, [this, alive = std::move( alive ), loadId, networkIndex, assetIndex]( const cmf::Data* loaded ) {
		if( !alive.expired() )
		{
			OnAssetLoaded( loadId, networkIndex, assetIndex, loaded );
		}
	} );
}

void AnimationNetwork::Impl::OnMarkersLoaded( uint32_t loadId, uint32_t networkIndex, uint32_t assetIndex, const cam::MarkerFile* markers )
{
	if( loadId != m_loadId )
	{
		return;
	}
	if( markers == nullptr )
	{
		m_networks[networkIndex].assetStates[assetIndex] = detail::LoadState::Failed;
		CompileIfReady();
		return;
	}
	// The asset stays pending until the CMF file is loaded
	m_networks[networkIndex].assetMarkers[assetIndex] = markers;
	RequestCmf( networkIndex, assetIndex, ToStdStringView( markers->cmfPath ) );
}

void AnimationNetwork::Impl::Unload()
{
	if( !m_data )
	{
		return;
	}
	// Callbacks of requests made for the current file are ignored from now on
	++m_loadId;
	for( const auto& network : m_networks )
	{
		for( uint32_t i = 0; i < network.assetStates.size(); ++i )
		{
			if( network.assetStates[i] == detail::LoadState::Unused )
			{
				continue;
			}
			const auto path = ToStdStringView( network.data->assets[i].path );
			if( !IsCamAsset( *network.data, i ) )
			{
				m_loader->ReleaseCmf( path );
				continue;
			}
			// The CMF path is read before the CAM file is released
			if( network.assetMarkers[i] != nullptr )
			{
				m_loader->ReleaseCmf( ToStdStringView( network.assetMarkers[i]->cmfPath ) );
			}
			m_loader->ReleaseCam( path );
		}
	}
	// The first file is the loaded one; the others were requested from the loader
	for( size_t i = 1; i < m_files.size(); ++i )
	{
		m_loader->ReleaseNetwork( m_files[i].path );
	}
	m_data = nullptr;
	m_compiled.reset();
	m_compileErrors.clear();
	m_networks.clear();
	m_files.clear();
	m_file.clear();
}

void AnimationNetwork::Impl::OnAssetLoaded( uint32_t loadId, uint32_t networkIndex, uint32_t assetIndex, const cmf::Data* data )
{
	if( loadId != m_loadId )
	{
		return;
	}
	auto& network = m_networks[networkIndex];
	network.assetData[assetIndex] = data;
	network.assetStates[assetIndex] = data ? detail::LoadState::Loaded : detail::LoadState::Failed;
	CompileIfReady();
}

void AnimationNetwork::Impl::OnNetworkLoaded( uint32_t loadId, uint32_t fileIndex, const can::Networks* networks )
{
	if( loadId != m_loadId )
	{
		return;
	}
	auto& file = m_files[fileIndex];
	if( networks == nullptr )
	{
		file.state = detail::LoadState::Failed;
	}
	else
	{
		// The loader validated the file
		file.state = detail::LoadState::Loaded;
		++m_requestDepth;
		AddFileNetworks( fileIndex, *networks );
		--m_requestDepth;
	}
	CompileIfReady();
}

void AnimationNetwork::Impl::CompileIfReady()
{
	// Callbacks may arrive while assets are still being requested, before all entries are set up
	if( !m_data || m_requestDepth > 0 || m_compiled || HasPendingAssets() || !m_compileErrors.empty() || !GetErrors().empty() )
	{
		return;
	}
	m_compiled = detail::CompileNetwork( *m_owner, m_compileErrors );
}

const can::NetworkData* AnimationNetwork::Impl::GetData() const
{
	return m_data;
}

const cmf::Metadata* AnimationNetwork::Impl::GetMetadata() const
{
	return m_data ? detail::GetMetadata( m_file.data() ) : nullptr;
}

const cmf::Data* AnimationNetwork::Impl::GetAssetData( uint32_t assetIndex ) const
{
	return m_data ? GetAssetData( 0, assetIndex ) : nullptr;
}

const cmf::Data* AnimationNetwork::Impl::GetAssetData( uint32_t networkIndex, uint32_t assetIndex ) const
{
	const auto& network = m_networks[networkIndex];
	if( assetIndex >= network.assetStates.size() || network.assetStates[assetIndex] != detail::LoadState::Loaded )
	{
		return nullptr;
	}
	return network.assetData[assetIndex];
}

const cam::MarkerFile* AnimationNetwork::Impl::GetAssetMarkers( uint32_t assetIndex ) const
{
	return m_data ? GetAssetMarkers( 0, assetIndex ) : nullptr;
}

const cam::MarkerFile* AnimationNetwork::Impl::GetAssetMarkers( uint32_t networkIndex, uint32_t assetIndex ) const
{
	const auto& network = m_networks[networkIndex];
	if( assetIndex >= network.assetStates.size() || network.assetStates[assetIndex] != detail::LoadState::Loaded )
	{
		return nullptr;
	}
	return network.assetMarkers[assetIndex];
}

const Skeleton* AnimationNetwork::Impl::GetSkeleton() const
{
	if( !m_data )
	{
		return nullptr;
	}
	if( !m_data->skeleton.empty() )
	{
		return m_data->skeleton.data();
	}
	if( m_data->skeletonAsset != can::NO_INDEX && IsCamAsset( *m_data, m_data->skeletonAsset ) )
	{
		return nullptr;
	}
	const auto* data = GetAssetData( m_data->skeletonAsset );
	return data ? detail::FindSkeleton( *data, ToStdStringView( m_data->skeletonName ) ) : nullptr;
}

uint32_t AnimationNetwork::Impl::GetScalarCurveCount() const
{
	return m_compiled ? m_compiled->scalarCurveCount : 0;
}

std::string_view AnimationNetwork::Impl::GetScalarCurveName( uint32_t index ) const
{
	if( !m_compiled || index >= m_compiled->scalarCurveCount )
	{
		return {};
	}
	return m_compiled->scalarCurveKeys[index].name;
}

AnimationChannelTargetType AnimationNetwork::Impl::GetScalarCurveType( uint32_t index ) const
{
	if( !m_compiled || index >= m_compiled->scalarCurveCount )
	{
		return AnimationChannelTargetType::Other;
	}
	return m_compiled->scalarCurveKeys[index].type;
}

uint32_t AnimationNetwork::Impl::GetSignalCount() const
{
	return m_compiled ? static_cast<uint32_t>( m_compiled->signals.size() ) : 0;
}

std::string_view AnimationNetwork::Impl::GetSignalName( uint32_t index ) const
{
	if( index >= GetSignalCount() )
	{
		return {};
	}
	return m_compiled->signals[index].name;
}

uint32_t AnimationNetwork::Impl::GetSignalArgumentCount( uint32_t index ) const
{
	if( index >= GetSignalCount() )
	{
		return 0;
	}
	return m_compiled->signals[index].argumentCount;
}

std::string_view AnimationNetwork::Impl::GetSignalArgumentName( uint32_t index, uint32_t argument ) const
{
	if( argument >= GetSignalArgumentCount( index ) )
	{
		return {};
	}
	return m_compiled->signals[index].argumentNames[argument]; // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index): argument is below the argument count, at most the array size
}

const Animation* AnimationNetwork::Impl::GetAnimation( const can::AnimationSampleNode& node ) const
{
	return m_data ? GetAnimation( 0, node.assetIndex, node.embeddedAnimation, ToStdStringView( node.animationName ) ) : nullptr;
}

const Animation* AnimationNetwork::Impl::GetAnimation( uint32_t networkIndex, uint32_t assetIndex, uint32_t embeddedAnimation, std::string_view animationName ) const
{
	if( embeddedAnimation != can::NO_INDEX )
	{
		return &m_networks[networkIndex].data->animations[embeddedAnimation];
	}
	const auto* data = GetAssetData( networkIndex, assetIndex );
	if( data == nullptr )
	{
		return nullptr;
	}
	return detail::FindAnimation( *data, animationName );
}

uint32_t AnimationNetwork::Impl::GetReferencedNetwork( uint32_t networkIndex, const can::NetworkReferenceNode& node ) const
{
	const auto& network = m_networks[networkIndex];
	if( node.embeddedNetwork != can::NO_INDEX )
	{
		return m_files[network.file].firstNetwork + node.embeddedNetwork;
	}
	if( node.assetIndex == can::NO_INDEX )
	{
		return can::NO_INDEX;
	}
	const auto& file = m_files[network.assetFiles[node.assetIndex]];
	return file.state == detail::LoadState::Loaded ? file.firstNetwork : can::NO_INDEX;
}

std::string AnimationNetwork::Impl::GetReferencedNetworkName( uint32_t networkIndex, const can::NetworkReferenceNode& node ) const
{
	if( node.embeddedNetwork != can::NO_INDEX )
	{
		return "embedded network #" + std::to_string( node.embeddedNetwork );
	}
	return "network '" + ToStdString( m_networks[networkIndex].data->assets[node.assetIndex].path ) + "'";
}

bool AnimationNetwork::Impl::IsPlayable( uint32_t networkIndex ) const
{
	std::vector<uint32_t> stack = { networkIndex };
	Problems problems;
	CollectNetworkProblems( networkIndex, stack, problems );
	return problems.errors.empty() && problems.cycle.empty();
}

bool AnimationNetwork::Impl::HasPendingAssets() const
{
	const auto pending = []( detail::LoadState state ) { return state == detail::LoadState::Pending; };
	return std::any_of( m_files.begin(), m_files.end(), [&pending]( const detail::LoadedNetworkFile& file ) { return pending( file.state ); } ) ||
		std::any_of( m_networks.begin(), m_networks.end(), [&pending]( const detail::LoadedNetwork& network ) { return std::any_of( network.assetStates.begin(), network.assetStates.end(), pending ); } );
}

std::vector<std::string> AnimationNetwork::Impl::GetErrors() const
{
	std::vector<std::string> errors;
	CollectProblems( &errors, nullptr );
	return errors;
}

std::vector<std::string> AnimationNetwork::Impl::GetWarnings() const
{
	std::vector<std::string> warnings;
	CollectProblems( nullptr, &warnings );
	return warnings;
}

void AnimationNetwork::Impl::CollectProblems( std::vector<std::string>* errorsOut, std::vector<std::string>* warningsOut ) const
{
	if( !m_data )
	{
		if( errorsOut != nullptr )
		{
			*errorsOut = { "No network is loaded" };
		}
		return;
	}
	Problems problems;
	const auto& data = *m_data;
	auto& errors = problems.errors;
	// Networks without a skeleton only animate scalar curves; an embedded skeleton is always available
	const auto skeletonState = data.skeletonAsset == can::NO_INDEX ? detail::LoadState::Unused : m_networks[0].assetStates[data.skeletonAsset];
	if( data.skeletonAsset != can::NO_INDEX && IsCamAsset( data, data.skeletonAsset ) )
	{
		errors.push_back( "Skeleton asset '" + ToStdString( data.assets[data.skeletonAsset].path ) + "' is a CAM file; the skeleton must come from a CMF file" );
	}
	else if( skeletonState == detail::LoadState::Failed )
	{
		errors.push_back( "Failed to load skeleton asset '" + ToStdString( data.assets[data.skeletonAsset].path ) + "'" );
	}
	else if( skeletonState == detail::LoadState::Loaded && !GetSkeleton() )
	{
		errors.push_back( "Skeleton '" + ToStdString( data.skeletonName ) + "' not found in '" + ToStdString( data.assets[data.skeletonAsset].path ) + "'" );
	}
	std::vector<uint32_t> stack = { 0 };
	CollectNetworkProblems( 0, stack, problems );
	detail::ValidateSyncGroups( problems.syncMembers, problems.warnings );
	if( !problems.cycle.empty() )
	{
		errors.push_back( "Network references form a cycle: " + problems.cycle );
	}
	errors.insert( errors.end(), m_compileErrors.begin(), m_compileErrors.end() );
	if( errorsOut != nullptr )
	{
		*errorsOut = std::move( errors );
	}
	if( warningsOut != nullptr )
	{
		*warningsOut = std::move( problems.warnings );
	}
}

// Referenced networks are validated recursively; stack ends the recursion at reference cycles
void AnimationNetwork::Impl::CollectNetworkProblems( uint32_t networkIndex, std::vector<uint32_t>& stack, Problems& problems ) const // NOLINT(misc-no-recursion): bounded by the reference cycle check
{
	const auto& data = *m_networks[networkIndex].data;
	if( data.graphs[0].interfaceOutputs.empty() )
	{
		problems.errors.emplace_back( "The root graph has no Output node" );
	}
	// Number of RuntimeAnimation nodes with each name
	std::map<std::string_view, uint32_t> runtimeNames;
	for( const auto& graph : data.graphs )
	{
		for( const auto& runtime : graph.runtimeAnimationNodes )
		{
			if( !runtime.name.empty() )
			{
				++runtimeNames[ToStdStringView( runtime.name )];
			}
		}
	}
	for( const auto& [name, count] : runtimeNames )
	{
		if( count > 1 )
		{
			problems.errors.push_back( "RuntimeAnimation name '" + std::string( name ) + "' is used by " + std::to_string( count ) + " nodes" );
		}
	}
	for( uint32_t g = 0; g < data.graphs.size(); ++g )
	{
		const auto& graph = data.graphs[g];
		for( uint32_t n = 0; n < graph.nodes.size(); ++n )
		{
			const auto& node = graph.nodes[n];
			const auto prefix = GetNodeLabel( g, n, node );
			for( uint32_t socket = 0; socket < detail::GetInputCount( data, graph, node ); ++socket )
			{
				if( detail::GetInputType( data, graph, node, socket ) == can::SocketType::Pose && !IsInputConnected( graph, n, socket ) )
				{
					problems.errors.push_back( prefix + "input '" + detail::GetInputName( data, graph, node, socket ) + "' is not connected" );
				}
			}
			ValidateNode( networkIndex, graph, n, prefix, stack, problems );
		}
	}
	// Expressions of the root network are checked when it is compiled; referenced networks are only compiled as part
	// of it, so their expressions are checked here
	if( networkIndex != 0 )
	{
		detail::CollectExpressionErrors( data, {}, problems.errors );
	}
}

void AnimationNetwork::Impl::ValidateNode( uint32_t networkIndex, const can::Graph& graph, uint32_t nodeIndex, const std::string& prefix, std::vector<uint32_t>& stack, Problems& problems ) const // NOLINT(misc-no-recursion): see CollectNetworkProblems
{
	const auto& node = graph.nodes[nodeIndex];
	auto& errors = problems.errors;
	auto& warnings = problems.warnings;
	const auto* skeleton = GetSkeleton();
	// Every node type needs a case; there is deliberately no default case
	switch( node.type )
	{
	case can::NodeType::AnimationSample: {
		const auto& sample = detail::GetNodeData<can::AnimationSampleNode>( graph, node );
		ValidateAnimationReference( networkIndex, sample.assetIndex, sample.embeddedAnimation, ToStdStringView( sample.animationName ), prefix, warnings );
		if( !sample.syncGroup.empty() )
		{
			problems.syncMembers.push_back( { ToStdString( sample.syncGroup ), sample.syncRole, IsInputConnected( graph, nodeIndex, 0 ), prefix } );
		}
		break;
	}
	case can::NodeType::NamedBoneWeights:
		ValidateBoneMask( detail::GetNodeData<can::NamedBoneWeightsNode>( graph, node ), skeleton, prefix, warnings );
		break;
	case can::NodeType::BoneWeights:
		ValidateBoneWeights( detail::GetNodeData<can::BoneWeightsNode>( graph, node ), skeleton, prefix, warnings );
		break;
	case can::NodeType::Expression:
		if( detail::GetNodeData<can::ExpressionNode>( graph, node ).expression.empty() )
		{
			errors.push_back( prefix + "no expression is set" );
		}
		break;
	case can::NodeType::RandomSwitch:
		ValidateRandomSwitch( detail::GetNodeData<can::RandomSwitchNode>( graph, node ), prefix, errors );
		break;
	case can::NodeType::StateMachine:
		ValidateStateMachine( *m_networks[networkIndex].data, detail::GetNodeData<can::StateMachineNode>( graph, node ), prefix, errors );
		break;
	case can::NodeType::NetworkReference:
		ValidateNetworkReference( networkIndex, graph, nodeIndex, prefix, stack, problems );
		break;
	case can::NodeType::Blend1D:
	case can::NodeType::Blend2D:
	case can::NodeType::AdditiveBlend1D:
	case can::NodeType::AdditiveBlend2D:
		ValidateBlendSpace( networkIndex, graph, node, prefix, problems );
		break;
	case can::NodeType::RuntimeAnimation:
		if( detail::GetNodeData<can::RuntimeAnimationNode>( graph, node ).name.empty() )
		{
			errors.push_back( prefix + "no name is set" );
		}
		break;
	case can::NodeType::Output:
	case can::NodeType::SubgraphInput:
	case can::NodeType::Parameter:
	case can::NodeType::RestPose:
	case can::NodeType::Blend:
	case can::NodeType::Switch:
	case can::NodeType::AdditiveBlend:
	case can::NodeType::Subgraph:
		// Unconnected pose inputs are reported for all node types by GetErrors
		break;
	}
}

void AnimationNetwork::Impl::ValidateAnimationReference( uint32_t networkIndex, uint32_t assetIndex, uint32_t embeddedAnimation, std::string_view animationName, const std::string& prefix, std::vector<std::string>& warnings ) const
{
	const auto& network = m_networks[networkIndex];
	if( embeddedAnimation != can::NO_INDEX )
	{
		return;
	}
	if( assetIndex == can::NO_INDEX )
	{
		warnings.push_back( prefix + "no animation asset is set" );
		return;
	}
	const auto state = network.assetStates[assetIndex];
	const auto path = ToStdString( network.data->assets[assetIndex].path );
	if( state == detail::LoadState::Failed )
	{
		const auto* markers = network.assetMarkers[assetIndex];
		const auto cmfNote = markers ? " (CMF file '" + ToStdString( markers->cmfPath ) + "')" : std::string();
		warnings.push_back( prefix + "failed to load animation asset '" + path + "'" + cmfNote );
	}
	else if( state == detail::LoadState::Loaded && !GetAnimation( networkIndex, assetIndex, embeddedAnimation, animationName ) )
	{
		const auto* markers = network.assetMarkers[assetIndex];
		if( markers )
		{
			warnings.push_back( prefix + "animation '" + std::string( animationName ) + "' of '" + path + "' not found in '" + ToStdString( markers->cmfPath ) + "'" );
		}
		else
		{
			warnings.push_back( prefix + "animation '" + std::string( animationName ) + "' not found in '" + path + "'" );
		}
	}
}

void AnimationNetwork::Impl::ValidateBlendSpace( uint32_t networkIndex, const can::Graph& graph, const can::Node& node, const std::string& prefix, Problems& problems ) const
{
	// Checks the animations of the node and, for additive nodes, their base poses
	const auto validateEntries = [this, networkIndex, &prefix, &problems]( const auto& entries ) {
		for( uint32_t i = 0; i < entries.size(); ++i )
		{
			const auto& entry = entries[i];
			const auto entryPrefix = prefix + "animation #" + std::to_string( i ) + ": ";
			const auto name = ToStdStringView( entry.animationName );
			ValidateAnimationReference( networkIndex, entry.assetIndex, entry.embeddedAnimation, name, entryPrefix, problems.warnings );
			if constexpr( std::is_same_v<std::decay_t<decltype( entry )>, can::AdditiveBlend1DEntry> || std::is_same_v<std::decay_t<decltype( entry )>, can::AdditiveBlend2DEntry> )
			{
				const auto* animation = GetAnimation( networkIndex, entry.assetIndex, entry.embeddedAnimation, name );
				detail::ValidateAdditiveBase( entry.basePose, entry.baseTime, animation, entryPrefix, problems.errors, problems.warnings );
			}
		}
	};
	switch( node.type )
	{
	case can::NodeType::Blend1D: {
		const auto& data = detail::GetNodeData<can::Blend1DNode>( graph, node );
		validateEntries( data.entries );
		detail::ValidateBlend1DSettings( GetBlend1DValues( data ), prefix, problems.errors, problems.warnings );
		break;
	}
	case can::NodeType::Blend2D: {
		const auto& data = detail::GetNodeData<can::Blend2DNode>( graph, node );
		validateEntries( data.entries );
		detail::ValidateBlend2DSettings( GetBlend2DValues( data ), prefix, problems.errors, problems.warnings );
		break;
	}
	case can::NodeType::AdditiveBlend1D: {
		const auto& data = detail::GetNodeData<can::AdditiveBlend1DNode>( graph, node );
		validateEntries( data.entries );
		detail::ValidateBlend1DSettings( GetBlend1DValues( data ), prefix, problems.errors, problems.warnings );
		break;
	}
	case can::NodeType::AdditiveBlend2D: {
		const auto& data = detail::GetNodeData<can::AdditiveBlend2DNode>( graph, node );
		validateEntries( data.entries );
		detail::ValidateBlend2DSettings( GetBlend2DValues( data ), prefix, problems.errors, problems.warnings );
		break;
	}
	default:
		break;
	}
}

void AnimationNetwork::Impl::ValidateNetworkReference( uint32_t networkIndex, const can::Graph& graph, uint32_t nodeIndex, const std::string& prefix, std::vector<uint32_t>& stack, Problems& problems ) const // NOLINT(misc-no-recursion): see CollectNetworkProblems
{
	const auto& network = m_networks[networkIndex];
	const auto& node = detail::GetNodeData<can::NetworkReferenceNode>( graph, graph.nodes[nodeIndex] );
	if( node.assetIndex == can::NO_INDEX && node.embeddedNetwork == can::NO_INDEX )
	{
		problems.warnings.push_back( prefix + "no network is set" );
		return;
	}
	const auto name = GetReferencedNetworkName( networkIndex, node );
	if( node.assetIndex != can::NO_INDEX )
	{
		const auto& file = m_files[network.assetFiles[node.assetIndex]];
		if( file.state == detail::LoadState::Failed )
		{
			problems.warnings.push_back( prefix + "failed to load " + name );
			return;
		}
		if( file.state != detail::LoadState::Loaded )
		{
			return;
		}
	}
	const auto target = GetReferencedNetwork( networkIndex, node );
	if( std::find( stack.begin(), stack.end(), target ) != stack.end() )
	{
		if( problems.cycle.empty() )
		{
			problems.cycle = prefix + name;
		}
		return;
	}
	const auto& targetData = *m_networks[target].data;
	if( !IsSameSkeleton( *m_data, targetData ) )
	{
		problems.warnings.push_back( prefix + name + " uses a different skeleton" );
	}
	for( uint32_t i = 0; i < node.inputs.size(); ++i )
	{
		const auto& input = node.inputs[i];
		const bool used = IsInputConnected( graph, nodeIndex, i ) || ( input.flags & can::REFERENCE_INPUT_OVERRIDDEN ) != 0;
		if( used && !HasParameter( targetData, ToStdStringView( input.name ) ) )
		{
			auto warning = prefix;
			warning.append( "input '" ).append( ToStdStringView( input.name ) ).append( "' doesn't match a parameter of " ).append( name ).append( " and is ignored" );
			problems.warnings.push_back( std::move( warning ) );
		}
	}

	stack.push_back( target );
	Problems nested;
	CollectNetworkProblems( target, stack, nested );
	stack.pop_back();
	const auto nestedPrefix = prefix + name + ": ";
	for( const auto& error : nested.errors )
	{
		problems.warnings.push_back( nestedPrefix + error + " (the node plays the rest pose)" );
	}
	for( const auto& warning : nested.warnings )
	{
		problems.warnings.push_back( nestedPrefix + warning );
	}
	if( problems.cycle.empty() && !nested.cycle.empty() )
	{
		problems.cycle = nestedPrefix + nested.cycle;
	}
	// A network with errors isn't played, so its samples don't join sync groups
	if( nested.errors.empty() )
	{
		for( auto& member : nested.syncMembers )
		{
			member.prefix = nestedPrefix + member.prefix;
			problems.syncMembers.push_back( std::move( member ) );
		}
	}
}

bool AnimationNetwork::Impl::IsReady() const
{
	return m_compiled != nullptr;
}

const can::NetworkData& AnimationNetwork::Impl::GetNetworkData( uint32_t networkIndex ) const
{
	return *m_networks[networkIndex].data;
}

const detail::CompiledNetwork* AnimationNetwork::Impl::GetCompiled() const
{
	return m_compiled.get();
}

uint32_t AnimationNetwork::Impl::GetLoadId() const
{
	return m_loadId;
}

AnimationNetwork::AnimationNetwork( AnimationAssetLoader& loader ) :
	m_impl( std::make_unique<Impl>( *this, loader ) )
{
}

AnimationNetwork::~AnimationNetwork() = default;

ValidationResult AnimationNetwork::Load( std::vector<uint8_t> file )
{
	return m_impl->Load( std::move( file ) );
}

const can::NetworkData* AnimationNetwork::GetData() const
{
	return m_impl->GetData();
}

const cmf::Metadata* AnimationNetwork::GetMetadata() const
{
	return m_impl->GetMetadata();
}

const cmf::Data* AnimationNetwork::GetAssetData( uint32_t assetIndex ) const
{
	return m_impl->GetAssetData( assetIndex );
}

const cam::MarkerFile* AnimationNetwork::GetAssetMarkers( uint32_t assetIndex ) const
{
	return m_impl->GetAssetMarkers( assetIndex );
}

const Skeleton* AnimationNetwork::GetSkeleton() const
{
	return m_impl->GetSkeleton();
}

uint32_t AnimationNetwork::GetScalarCurveCount() const
{
	return m_impl->GetScalarCurveCount();
}

std::string_view AnimationNetwork::GetScalarCurveName( uint32_t index ) const
{
	return m_impl->GetScalarCurveName( index );
}

AnimationChannelTargetType AnimationNetwork::GetScalarCurveType( uint32_t index ) const
{
	return m_impl->GetScalarCurveType( index );
}

uint32_t AnimationNetwork::GetSignalCount() const
{
	return m_impl->GetSignalCount();
}

std::string_view AnimationNetwork::GetSignalName( uint32_t index ) const
{
	return m_impl->GetSignalName( index );
}

uint32_t AnimationNetwork::GetSignalArgumentCount( uint32_t index ) const
{
	return m_impl->GetSignalArgumentCount( index );
}

std::string_view AnimationNetwork::GetSignalArgumentName( uint32_t index, uint32_t argument ) const
{
	return m_impl->GetSignalArgumentName( index, argument );
}

const Animation* AnimationNetwork::GetAnimation( const can::AnimationSampleNode& node ) const
{
	return m_impl->GetAnimation( node );
}

bool AnimationNetwork::HasPendingAssets() const
{
	return m_impl->HasPendingAssets();
}

std::vector<std::string> AnimationNetwork::GetErrors() const
{
	return m_impl->GetErrors();
}

std::vector<std::string> AnimationNetwork::GetWarnings() const
{
	return m_impl->GetWarnings();
}

bool AnimationNetwork::IsReady() const
{
	return m_impl->IsReady();
}

std::shared_ptr<const RuntimeAnimation> AnimationNetwork::PrepareRuntimeAnimation( const Animation& animation, const cam::MarkerFile* markers, std::vector<std::string>* warnings ) const
{
	const auto name = ToStdStringView( animation.name );
	const auto warn = [warnings]( std::string warning ) {
		if( warnings != nullptr )
		{
			warnings->push_back( std::move( warning ) );
		}
	};
	if( !IsReady() )
	{
		warn( "The network is not ready" );
		return nullptr;
	}
	const auto& compiled = *m_impl->GetCompiled();
	auto data = std::make_unique<detail::RuntimeAnimationData>();
	data->network = this;
	data->loadId = m_impl->GetLoadId();
	data->name = name;
	data->duration = std::max( animation.duration, 0.f );
	if( markers != nullptr )
	{
		data->markers = cam::FindAnimationMarkers( *markers, name );
		if( data->markers == nullptr )
		{
			warn( "The CAM file has no markers for animation '" + std::string( name ) + "'; it is played without markers" );
		}
	}
	std::vector<detail::UnboundFloatCurve> unbound;
	detail::BindAnimationCurves( animation, data->markers, compiled.skeleton, compiled.scalarCurveKeys, data->vectorCurves, data->quaternionCurves, data->floatCurves, &unbound );
	// Scalar curves the network doesn't animate are added to the instances that play the animation
	for( const auto& [id, curve] : unbound )
	{
		const auto it = std::find( data->extraCurveKeys.begin(), data->extraCurveKeys.end(), id );
		const auto index = static_cast<uint32_t>( it - data->extraCurveKeys.begin() );
		if( it == data->extraCurveKeys.end() )
		{
			data->extraCurveKeys.push_back( id );
		}
		data->extraFloatCurves.push_back( curve );
		data->extraFloatCurves.back().bone = index;
	}
	if( data->vectorCurves.empty() && data->quaternionCurves.empty() && data->floatCurves.empty() && data->extraFloatCurves.empty() )
	{
		warn( "Animation '" + std::string( name ) + "' animates no bone of the network and no scalar curve" );
		return nullptr;
	}

	// The animation hides its pose input if every bone and scalar curve has a curve
	std::vector<bool> animated( static_cast<size_t>( compiled.boneCount ) + compiled.scalarCurveCount, false );
	for( const auto& curve : data->vectorCurves )
	{
		animated[curve.bone] = true;
	}
	for( const auto& curve : data->quaternionCurves )
	{
		animated[curve.bone] = true;
	}
	for( const auto& curve : data->floatCurves )
	{
		animated[compiled.boneCount + curve.bone] = true;
	}
	data->coversPose = std::all_of( animated.begin(), animated.end(), []( bool value ) { return value; } );

	if( data->markers != nullptr )
	{
		detail::AppendMarkerInfos( *data->markers, data->duration, data->markerInfos, data->rangeInfos );
		// Animations of the network that play the same markers with the same times report them in the same way
		for( uint32_t s = 0; s < compiled.markerSetCount; ++s )
		{
			const auto& set = compiled.markerSets[s];
			const auto sameMarkers = set.markers == data->markers && set.markerCount == data->markerInfos.size() && set.rangeCount == data->rangeInfos.size();
			const auto sameMarker = []( const detail::MarkerInfo& a, const detail::MarkerInfo& b ) { return a.marker == b.marker && a.time == b.time; };
			const auto sameRange = []( const detail::RangeInfo& a, const detail::RangeInfo& b ) { return a.range == b.range && a.beginTime == b.beginTime && a.endTime == b.endTime; };
			if( sameMarkers && std::equal( data->markerInfos.begin(), data->markerInfos.end(), compiled.markers + set.firstMarker, sameMarker ) && std::equal( data->rangeInfos.begin(), data->rangeInfos.end(), compiled.ranges + set.firstRange, sameRange ) )
			{
				data->compiledMarkerSet = s;
				data->markerInfos.clear();
				data->rangeInfos.clear();
				break;
			}
		}
	}
	return std::shared_ptr<const RuntimeAnimation>( new RuntimeAnimation( std::move( data ) ) );
}

RuntimeAnimation::RuntimeAnimation( std::unique_ptr<detail::RuntimeAnimationData> data ) :
	m_data( std::move( data ) )
{
}

RuntimeAnimation::~RuntimeAnimation() = default;

std::string_view RuntimeAnimation::GetName() const
{
	return m_data->name;
}

float RuntimeAnimation::GetDuration() const
{
	return m_data->duration;
}

bool RuntimeAnimation::HasMarkers() const
{
	return m_data->markers != nullptr;
}

cam::BlendSettings RuntimeAnimation::GetBlendIn() const
{
	return m_data->markers != nullptr ? m_data->markers->blendIn : cam::BlendSettings{};
}

cam::BlendSettings RuntimeAnimation::GetBlendOut() const
{
	return m_data->markers != nullptr ? m_data->markers->blendOut : cam::BlendSettings{};
}

AnimationNodeTypeInfo GetAnimationNodeTypeInfo( AnimationNodeType type )
{
	// The public socket description mirrors the internal one, so that the internal socket tables can be exposed
	static_assert( sizeof( AnimationSocketInfo ) == sizeof( detail::SocketInfo ) && alignof( AnimationSocketInfo ) == alignof( detail::SocketInfo ) );
	static_assert( offsetof( AnimationSocketInfo, name ) == offsetof( detail::SocketInfo, name ) && offsetof( AnimationSocketInfo, type ) == offsetof( detail::SocketInfo, type ) && offsetof( AnimationSocketInfo, defaultValue ) == offsetof( detail::SocketInfo, defaultValue ) && offsetof( AnimationSocketInfo, valueKind ) == offsetof( detail::SocketInfo, valueKind ) );
	static_assert( static_cast<uint8_t>( AnimationValueKind::Number ) == static_cast<uint8_t>( detail::ValueKind::Number ) && static_cast<uint8_t>( AnimationValueKind::Boolean ) == static_cast<uint8_t>( detail::ValueKind::Boolean ) && static_cast<uint8_t>( AnimationValueKind::Integer ) == static_cast<uint8_t>( detail::ValueKind::Integer ) );
	const auto info = detail::GetNodeTypeInfo( type );
	AnimationNodeTypeInfo result;
	result.name = info.name;
	result.layout = static_cast<AnimationSocketLayout>( info.layout );
	result.inputs = reinterpret_cast<const AnimationSocketInfo*>( info.inputs ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the layouts are checked by the static_asserts above
	result.inputCount = info.inputCount;
	result.hasOutput = info.hasOutput;
	result.outputType = info.outputType;
	result.outputName = info.outputName;
	// Subgraph nodes reference their graph instead of having settings; StateMachine nodes have both
	result.hasSettings = info.hasData && type != AnimationNodeType::Subgraph;
	return result;
}

std::vector<float> GetBlend1DWeights( const std::vector<float>& positions, float x )
{
	std::vector<float> weights( positions.size(), 0.f );
	if( positions.empty() )
	{
		return weights;
	}
	std::vector<uint32_t> order( positions.size() );
	std::iota( order.begin(), order.end(), 0u );
	std::sort( order.begin(), order.end(), [&positions]( uint32_t a, uint32_t b ) { return positions[a] < positions[b]; } );
	std::vector<float> sorted;
	sorted.reserve( positions.size() );
	for( const auto index : order )
	{
		sorted.push_back( positions[index] );
	}
	const auto segment = detail::FindBlend1DSegment( sorted.data(), static_cast<uint32_t>( sorted.size() ), x );
	weights[order[segment.lower]] = 1.f - segment.alpha;
	if( segment.alpha > 0.f )
	{
		weights[order[segment.lower + 1]] = segment.alpha;
	}
	return weights;
}

float GetBlend1DSpeedScale( float x, float minX, float maxX )
{
	return detail::GetBlend1DSpeedScale( x, minX, maxX );
}

namespace
{
detail::Blend2DLayout BuildLayout( const std::vector<Vector2>& positions, const AnimationBlend2DRange& range )
{
	std::vector<detail::Blend2DPoint> points;
	points.reserve( positions.size() );
	for( const auto& position : positions )
	{
		points.push_back( detail::ScaleBlend2DPoint( position.x, position.y, range.minX, range.maxX, range.minY, range.maxY ) );
	}
	return detail::BuildBlend2DLayout( std::move( points ) );
}
}

std::vector<float> GetBlend2DWeights( const std::vector<Vector2>& positions, float x, float y, const AnimationBlend2DRange& range )
{
	std::vector<float> weights( positions.size(), 0.f );
	if( positions.empty() )
	{
		return weights;
	}
	const auto contributors = detail::FindBlend2DContributors( BuildLayout( positions, range ), detail::ScaleBlend2DPoint( x, y, range.minX, range.maxX, range.minY, range.maxY ) );
	for( const auto& contributor : contributors )
	{
		weights[contributor.entry] += contributor.weight;
	}
	return weights;
}

std::vector<std::array<uint32_t, 3>> GetBlend2DTriangles( const std::vector<Vector2>& positions, const AnimationBlend2DRange& range )
{
	return BuildLayout( positions, range ).triangles;
}

namespace can
{
ValidationResult ValidateFile( const void* data, size_t size )
{
	return cmf::detail::ValidateCanFile( data, size );
}

const Networks& GetNetworks( const void* file )
{
	return cmf::detail::GetNetworks( file );
}
}

namespace detail
{
const can::NetworkData& NetworkAccess::GetData( const AnimationNetwork& network, uint32_t networkIndex )
{
	return network.m_impl->GetNetworkData( networkIndex );
}

const Animation* NetworkAccess::GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::AnimationSampleNode& node )
{
	return network.m_impl->GetAnimation( networkIndex, node.assetIndex, node.embeddedAnimation, ToStdStringView( node.animationName ) );
}

const Animation* NetworkAccess::GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::Blend1DEntry& entry )
{
	return network.m_impl->GetAnimation( networkIndex, entry.assetIndex, entry.embeddedAnimation, ToStdStringView( entry.animationName ) );
}

const Animation* NetworkAccess::GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::Blend2DEntry& entry )
{
	return network.m_impl->GetAnimation( networkIndex, entry.assetIndex, entry.embeddedAnimation, ToStdStringView( entry.animationName ) );
}

const Animation* NetworkAccess::GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::AdditiveBlend1DEntry& entry )
{
	return network.m_impl->GetAnimation( networkIndex, entry.assetIndex, entry.embeddedAnimation, ToStdStringView( entry.animationName ) );
}

const Animation* NetworkAccess::GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::AdditiveBlend2DEntry& entry )
{
	return network.m_impl->GetAnimation( networkIndex, entry.assetIndex, entry.embeddedAnimation, ToStdStringView( entry.animationName ) );
}

const cam::MarkerFile* NetworkAccess::GetMarkers( const AnimationNetwork& network, uint32_t networkIndex, uint32_t assetIndex )
{
	return assetIndex == can::NO_INDEX ? nullptr : network.m_impl->GetAssetMarkers( networkIndex, assetIndex );
}

std::string_view NetworkAccess::GetAssetPath( const AnimationNetwork& network, uint32_t networkIndex, uint32_t assetIndex )
{
	return ToStdStringView( network.m_impl->GetNetworkData( networkIndex ).assets[assetIndex].path );
}

uint32_t NetworkAccess::GetPlayedNetwork( const AnimationNetwork& network, uint32_t networkIndex, const can::NetworkReferenceNode& node )
{
	const auto target = network.m_impl->GetReferencedNetwork( networkIndex, node );
	return target != can::NO_INDEX && network.m_impl->IsPlayable( target ) ? target : can::NO_INDEX;
}

const CompiledNetwork* NetworkAccess::GetCompiled( const AnimationNetwork& network )
{
	return network.m_impl->GetCompiled();
}

uint32_t NetworkAccess::GetLoadId( const AnimationNetwork& network )
{
	return network.m_impl->GetLoadId();
}

const RuntimeAnimationData& NetworkAccess::GetRuntimeData( const RuntimeAnimation& animation )
{
	return *animation.m_data;
}
}
}
