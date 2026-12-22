// Copyright © 2026 CCP ehf.

#include "cmf/animationnetworkbuilder.h"
#include "cmf/writer.h"

#include "animationnetworkformat.h"

#include <ccpparser.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <numeric>
#include <set>
#include <type_traits>
#include <utility>
#include <variant>

namespace cmf
{
namespace detail
{
/** Implementation of AnimationGraphBuilder; the public methods have the same meaning as those of
* AnimationGraphBuilder, with the graphs and the network builder given as their implementations. The implementation
* owns the AnimationGraphBuilder object handed out for it. */
class AnimationGraphBuilderImpl
{
public:
	static constexpr uint32_t INVALID_INDEX = AnimationGraphBuilder::INVALID_INDEX;

	~AnimationGraphBuilderImpl() = default;
	AnimationGraphBuilderImpl( const AnimationGraphBuilderImpl& ) = delete;
	AnimationGraphBuilderImpl( AnimationGraphBuilderImpl&& ) = delete;
	AnimationGraphBuilderImpl& operator=( const AnimationGraphBuilderImpl& ) = delete;
	AnimationGraphBuilderImpl& operator=( AnimationGraphBuilderImpl&& ) = delete;

	/** Returns the object handed out for the graph. */
	[[nodiscard]] AnimationGraphBuilder& GetFacade();
	[[nodiscard]] const AnimationGraphBuilder& GetFacade() const;

	template <typename T>
	[[nodiscard]] const T* GetSettings( AnimationNodeId node ) const
	{
		const auto* data = GetNode( node );
		return data ? std::get_if<T>( &data->settings ) : nullptr;
	}

	AnimationNodeId AddNode( AnimationNodeType type );
	bool RemoveNode( AnimationNodeId node );
	[[nodiscard]] bool IsValid( AnimationNodeId node ) const;
	[[nodiscard]] std::vector<AnimationNodeId> GetNodes() const;
	[[nodiscard]] const AnimationNode* GetNode( AnimationNodeId node ) const;
	[[nodiscard]] AnimationNodeId GetOutputNode() const;
	[[nodiscard]] const std::vector<AnimationNodeId>& GetInterfaceInputs() const;
	[[nodiscard]] const std::vector<AnimationNodeId>& GetInterfaceOutputs() const;
	[[nodiscard]] const AnimationGraphBuilderImpl* GetParent() const;
	[[nodiscard]] bool HasInterface() const;
	[[nodiscard]] const AnimationNetworkBuilderImpl& GetNetwork() const;
	ValidationResult SetNodeName( AnimationNodeId node, std::string_view name );
	[[nodiscard]] uint32_t GetInputCount( AnimationNodeId node ) const;
	[[nodiscard]] uint32_t GetOutputCount( AnimationNodeId node ) const;
	[[nodiscard]] AnimationSocketType GetInputType( AnimationSocketRef input ) const;
	[[nodiscard]] AnimationSocketType GetOutputType( AnimationSocketRef output ) const;
	[[nodiscard]] std::string GetInputName( AnimationSocketRef input ) const;
	[[nodiscard]] AnimationValueKind GetInputValueKind( AnimationSocketRef input ) const;
	[[nodiscard]] std::string GetOutputName( AnimationSocketRef output ) const;
	ValidationResult Connect( AnimationSocketRef from, AnimationSocketRef to );
	bool Disconnect( AnimationSocketRef to );
	[[nodiscard]] std::optional<AnimationSocketRef> GetConnection( AnimationSocketRef to ) const;
	[[nodiscard]] const std::vector<AnimationEdge>& GetEdges() const;
	ValidationResult SetInputConstant( AnimationSocketRef input, float value );
	ValidationResult SetAnimation( AnimationNodeId node, std::string_view assetPath, std::string_view animationName );
	ValidationResult SetSyncGroup( AnimationNodeId node, std::string_view syncGroup );
	ValidationResult SetSyncRole( AnimationNodeId node, AnimationSyncRole role );
	ValidationResult SetNetworkReference( AnimationNodeId node, std::string_view networkPath );
	ValidationResult SetReferenceInputs( AnimationNodeId node, std::vector<AnimationReferenceInput> inputs );
	ValidationResult RefreshReferenceInputs( AnimationNodeId node );
	ValidationResult SetReferenceInputOverridden( AnimationSocketRef input, bool overridden );
	[[nodiscard]] bool AreReferenceInputsOutOfDate( AnimationNodeId node ) const;
	ValidationResult SetBlend1D( AnimationNodeId node, AnimationBlend1DSettings settings );
	ValidationResult SetBlend2D( AnimationNodeId node, AnimationBlend2DSettings settings );
	ValidationResult SetAdditiveBlend( AnimationNodeId node, AnimationAdditiveBlendSettings settings );
	ValidationResult SetAdditiveBlend1D( AnimationNodeId node, AnimationAdditiveBlend1DSettings settings );
	ValidationResult SetAdditiveBlend2D( AnimationNodeId node, AnimationAdditiveBlend2DSettings settings );
	ValidationResult SetRuntimeAnimationName( AnimationNodeId node, std::string_view name );
	ValidationResult SetPoseInputCount( AnimationNodeId node, uint32_t count );
	ValidationResult SetRandomWeights( AnimationNodeId node, std::vector<float> weights );
	ValidationResult SetRerollOnActivate( AnimationNodeId node, bool reroll );
	ValidationResult SetBoneMask( AnimationNodeId node, std::string_view maskName );
	ValidationResult SetMaskCurveWeight( AnimationNodeId node, float weight );
	ValidationResult SetBoneWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight );
	ValidationResult SetCurveWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight );
	ValidationResult SetExpression( AnimationNodeId node, std::string_view expression, std::vector<std::string> inputNames );
	ValidationResult SetParameter( AnimationNodeId node, uint32_t parameterIndex );
	ValidationResult SetInterfaceSocket( AnimationNodeId node, std::string_view name, AnimationSocketType type );
	[[nodiscard]] AnimationGraphBuilderImpl* GetSubgraph( AnimationNodeId node );
	[[nodiscard]] const AnimationGraphBuilderImpl* GetSubgraph( AnimationNodeId node ) const;
	uint32_t AddState( AnimationNodeId node, std::string_view name );
	ValidationResult RemoveState( AnimationNodeId node, uint32_t state );
	ValidationResult SetStateName( AnimationNodeId node, uint32_t state, std::string_view name );
	ValidationResult SetStartState( AnimationNodeId node, uint32_t state );
	ValidationResult SetResumeOnActivate( AnimationNodeId node, bool resume );
	uint32_t AddTransition( AnimationNodeId node, const AnimationTransition& transition );
	ValidationResult SetTransition( AnimationNodeId node, uint32_t index, const AnimationTransition& transition );
	ValidationResult RemoveTransition( AnimationNodeId node, uint32_t index );
	[[nodiscard]] AnimationGraphBuilderImpl* GetStateGraph( AnimationNodeId node, uint32_t state );
	[[nodiscard]] const AnimationGraphBuilderImpl* GetStateGraph( AnimationNodeId node, uint32_t state ) const;
	[[nodiscard]] ValidationResult ValidateTransition( AnimationNodeId node, const AnimationTransition& transition ) const;

private:
	friend class AnimationNetworkBuilderImpl;

	struct Slot
	{
		uint32_t generation = 0;
		bool alive = false;
		AnimationNode node;
		std::unique_ptr<AnimationGraphBuilderImpl> subgraph;
		/** Graphs of the states of a StateMachine node, in state index order. */
		std::vector<std::unique_ptr<AnimationGraphBuilderImpl>> states;
	};

	AnimationGraphBuilderImpl( AnimationNetworkBuilderImpl& network, AnimationGraphBuilderImpl* parent, AnimationNodeId ownerNode, bool hasInterface );

	/** Calls visitor for each graph contained in a slot: its subgraph and its state graphs. */
	template <typename Visitor>
	static void ForEachChildGraph( const Slot& slot, const Visitor& visitor )
	{
		if( slot.subgraph )
		{
			visitor( *slot.subgraph );
		}
		for( const auto& state : slot.states )
		{
			visitor( *state );
		}
	}
	/** Replaces the contents of this empty graph with a copy of another graph, keeping node handles, and acquires the
	* assets and networks the copied nodes reference. */
	void CopyFrom( const AnimationGraphBuilderImpl& source );
	/** Checks the parts of a transition that SetTransition requires to be valid: everything except the expression. */
	[[nodiscard]] ValidationResult CheckTransition( AnimationNodeId node, const AnimationTransition& transition ) const;

	Slot* FindSlot( AnimationNodeId node );
	[[nodiscard]] const Slot* FindSlot( AnimationNodeId node ) const;
	Slot* FindSlot( AnimationNodeId node, AnimationNodeType type, ValidationResult& result );
	template <typename Settings>
	ValidationResult SetBlendSpace( AnimationNodeId node, AnimationNodeType type, Settings settings );
	[[nodiscard]] bool IsReachable( AnimationNodeId from, AnimationNodeId to ) const;
	[[nodiscard]] static AnimationSocketType GetSocketType( const Slot& slot, uint32_t socket, bool input );
	void RemoveEdgesIf( const std::function<bool( const AnimationEdge& )>& predicate );
	void OnInterfaceSocketRemoved( bool input, uint32_t socket );
	void OnInterfaceSocketChanged( bool input, uint32_t socket );
	void ReleaseAssets();
	void MarkModified();

	AnimationNetworkBuilderImpl* m_network = nullptr;
	AnimationGraphBuilderImpl* m_parent = nullptr;
	AnimationNodeId m_ownerNode;
	/** True for subgraphs, whose SubgraphInput and Output nodes are the sockets of their Subgraph node. False for the
	* root graph and state graphs. */
	bool m_hasInterface = false;
	std::vector<Slot> m_slots;
	std::vector<AnimationEdge> m_edges;
	std::vector<AnimationNodeId> m_interfaceInputs;
	std::vector<AnimationNodeId> m_interfaceOutputs;
	AnimationGraphBuilder m_facade;
};

/** Implementation of AnimationNetworkBuilder; the public methods have the same meaning as those of
* AnimationNetworkBuilder. */
class AnimationNetworkBuilderImpl
{
public:
	static constexpr uint32_t INVALID_PARAMETER = AnimationNetworkBuilder::INVALID_PARAMETER;
	static constexpr uint32_t INVALID_SIGNAL = AnimationNetworkBuilder::INVALID_SIGNAL;

	AnimationNetworkBuilderImpl( AnimationNetworkBuilder& owner, AnimationAssetLoader& loader );
	~AnimationNetworkBuilderImpl();
	AnimationNetworkBuilderImpl( const AnimationNetworkBuilderImpl& ) = delete;
	AnimationNetworkBuilderImpl( AnimationNetworkBuilderImpl&& ) = delete;
	AnimationNetworkBuilderImpl& operator=( const AnimationNetworkBuilderImpl& ) = delete;
	AnimationNetworkBuilderImpl& operator=( AnimationNetworkBuilderImpl&& ) = delete;

	/** Returns the network builder this implements. */
	[[nodiscard]] const AnimationNetworkBuilder& GetFacade() const;

	void SetSkeleton( std::string_view assetPath, std::string_view skeletonName );
	[[nodiscard]] const std::string& GetSkeletonPath() const;
	[[nodiscard]] const std::string& GetSkeletonName() const;
	[[nodiscard]] const Skeleton* GetSkeleton() const;
	ValidationResult EmbedAsset( std::string_view assetPath, std::vector<uint8_t> file );
	bool RemoveEmbeddedAsset( std::string_view assetPath );
	[[nodiscard]] std::vector<std::string> GetEmbeddedAssetPaths() const;
	[[nodiscard]] const std::vector<uint8_t>* GetEmbeddedAsset( std::string_view assetPath ) const;
	void SetOwnPath( std::string_view assetPath );
	[[nodiscard]] const std::string& GetOwnPath() const;
	uint32_t AddParameter( const AnimationParameter& parameter );
	ValidationResult SetParameter( uint32_t index, const AnimationParameter& parameter );
	ValidationResult RemoveParameter( uint32_t index );
	[[nodiscard]] uint32_t FindParameter( std::string_view name ) const;
	[[nodiscard]] const std::vector<AnimationParameter>& GetParameters() const;
	uint32_t AddSignal( const AnimationSignal& signal );
	ValidationResult SetSignal( uint32_t index, const AnimationSignal& signal );
	ValidationResult RemoveSignal( uint32_t index );
	[[nodiscard]] uint32_t FindSignal( std::string_view name ) const;
	[[nodiscard]] const std::vector<AnimationSignal>& GetSignals() const;
	[[nodiscard]] ValidationResult ValidateSignalExpression( const std::vector<std::string>& argumentNames, std::string_view expression ) const;
	bool SetMetadata( std::string_view key, std::string_view value );
	bool RemoveMetadata( std::string_view key );
	[[nodiscard]] const std::map<std::string, std::string, std::less<>>& GetMetadata() const;
	[[nodiscard]] AnimationGraphBuilderImpl& GetRootGraph();
	[[nodiscard]] const AnimationGraphBuilderImpl& GetRootGraph() const;
	[[nodiscard]] bool HasPendingAssets() const;
	[[nodiscard]] std::vector<std::string> GetErrors() const;
	[[nodiscard]] std::vector<std::string> GetWarnings() const;
	[[nodiscard]] bool IsReady() const;
	[[nodiscard]] const cmf::Data* GetAssetData( std::string_view assetPath ) const;
	[[nodiscard]] const cam::MarkerFile* GetAssetMarkers( std::string_view assetPath ) const;
	[[nodiscard]] const Animation* GetAnimation( std::string_view assetPath, std::string_view animationName ) const;
	[[nodiscard]] const can::NetworkData* GetReferencedNetwork( std::string_view networkPath ) const;
	[[nodiscard]] ValidationResult Save( std::vector<uint8_t>& file ) const;
	[[nodiscard]] std::vector<AnimationGraphLayout> GetSaveLayout() const;
	[[nodiscard]] std::vector<AnimationGraphLayout> GetLayout() const;
	void Clear();
	void CopyFrom( const AnimationNetworkBuilderImpl& source );
	[[nodiscard]] uint64_t GetGeneration() const;

private:
	friend class AnimationGraphBuilderImpl;
	class Serializer;

	enum class AssetState : uint8_t
	{
		Pending,
		Loaded,
		Failed,
	};

	struct AssetEntry
	{
		AssetState state = AssetState::Pending;
		const cmf::Data* data = nullptr;
		/** Contents of a loaded CAM file, or nullptr. Once it is set, the CMF file it references is requested too. */
		const cam::MarkerFile* markers = nullptr;
		uint32_t referenceCount = 0;
		uint32_t requestId = 0;
		bool embedded = false;
	};

	struct EmbeddedAsset
	{
		/** Original file contents, returned by GetEmbeddedAsset. */
		std::vector<uint8_t> file;
		/** Copy of the file with offsets converted to pointers; data or networks points into it. */
		std::vector<uint8_t> loaded;
		/** Contents of a CMF file, or nullptr. */
		const cmf::Data* data = nullptr;
		/** Contents of a CAN file, or nullptr. */
		const can::Networks* networks = nullptr;
	};

	/** A CAN file referenced by a NetworkReference node, or by a network referenced by one. */
	struct NetworkEntry
	{
		AssetState state = AssetState::Pending;
		const can::Networks* networks = nullptr;
		/** Why loading failed, if the builder knows it; the loader reports why it couldn't load a file. */
		std::string error;
		/** Number of NetworkReference nodes of this network referencing the file. */
		uint32_t referenceCount = 0;
		uint32_t requestId = 0;
		bool embedded = false;
		/** The file was requested from the loader and must be released. */
		bool requested = false;
	};

	void AcquireAsset( const std::string& assetPath );
	void ReleaseAsset( const std::string& assetPath );
	void RequestFromLoader( const std::string& assetPath, AssetEntry& entry );
	void ReleaseFromLoader( const std::string& assetPath, const AssetEntry& entry );
	void RequestCmf( std::string_view path, uint32_t requestId );
	[[nodiscard]] AssetEntry* FindRequest( uint32_t requestId );
	void OnMarkersLoaded( uint32_t requestId, const cam::MarkerFile* markers );
	void OnAssetLoaded( uint32_t requestId, const cmf::Data* data );
	ValidationResult EmbedNetwork( const std::string& assetPath, std::vector<uint8_t> file );
	void AcquireNetwork( const std::string& networkPath );
	void ReleaseNetwork( const std::string& networkPath );
	void LoadNetwork( const std::string& networkPath, NetworkEntry& entry );
	void OnNetworkLoaded( uint32_t requestId, const can::Networks* networks );
	void UpdateReferencedNetworks();
	[[nodiscard]] std::vector<std::string> FindReferenceCycle( const std::string& networkPath ) const;
	void ValidateNetworkReference( const AnimationGraphBuilderImpl& graph, AnimationNodeId id, const AnimationNetworkReferenceSettings& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	void CollectProblems( std::vector<std::string>* errors, std::vector<std::string>* warnings ) const;
	void ValidateNode( const AnimationGraphBuilderImpl& graph, AnimationNodeId id, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	void ValidateStateMachine( const AnimationGraphBuilderImpl& graph, AnimationNodeId id, const AnimationStateMachineSettings& settings, const std::string& prefix, std::vector<std::string>& errors ) const;
	[[nodiscard]] ValidationResult ParseTransitionExpression( const std::string& expression, const std::vector<std::string>* argumentNames ) const;
	[[nodiscard]] ValidationResult CheckSignal( uint32_t index, const AnimationSignal& signal ) const;
	void ValidateSignals( std::vector<std::string>& errors ) const;
	void ValidateAnimationAsset( const std::string& assetPath, const std::string& animationName, const std::string& prefix, std::vector<std::string>& warnings ) const;
	template <typename Entry>
	void ValidateBlendEntries( const std::vector<Entry>& entries, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	template <typename Entry>
	void ValidateBlend1D( const AnimationBlend1DSettingsOf<Entry>& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	template <typename Entry>
	void ValidateBlend2D( const AnimationBlend2DSettingsOf<Entry>& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	/** Adds the sync group members of a node: an AnimationSample node with a sync group, or the members in the loaded
	* network played by a NetworkReference node. */
	void CollectSyncGroupMembers( const AnimationGraphBuilderImpl& graph, AnimationNodeId id, const std::string& prefix, std::vector<detail::SyncGroupMember>& members ) const;
	[[nodiscard]] bool IsParameterReferenced( uint32_t index ) const;
	void ShiftParameterReferences( uint32_t removedIndex );
	void ShiftSignalReferences( uint32_t removedIndex );
	void MarkModified();

	AnimationAssetLoader* m_loader = nullptr;
	std::shared_ptr<bool> m_aliveToken;
	std::map<std::string, AssetEntry, std::less<>> m_assets;
	std::map<std::string, EmbeddedAsset, std::less<>> m_embeddedAssets;
	/** CAN files referenced directly by NetworkReference nodes, or indirectly by the networks they reference. */
	std::map<std::string, NetworkEntry, std::less<>> m_networks;
	/** True while UpdateReferencedNetworks runs, so that loader callbacks don't start it again. */
	bool m_updatingNetworks = false;
	std::string m_ownPath;
	uint32_t m_nextRequestId = 1;
	std::string m_skeletonPath;
	std::string m_skeletonName;
	std::vector<AnimationParameter> m_parameters;
	std::vector<AnimationSignal> m_signals;
	std::map<std::string, std::string, std::less<>> m_metadata;
	uint64_t m_generation = 1;
	std::unique_ptr<AnimationGraphBuilderImpl> m_rootGraph;
	/** The network builder this implements. */
	AnimationNetworkBuilder* m_owner = nullptr;
};
}

using GraphImpl = detail::AnimationGraphBuilderImpl;
using NetworkImpl = detail::AnimationNetworkBuilderImpl;

namespace
{

ValidationResult Ok()
{
	return { true, {} };
}

ValidationResult Error( std::string message )
{
	return { false, std::move( message ) };
}

bool IsInputConnected( const can::Graph& graph, uint32_t node, uint32_t socket )
{
	return std::any_of( graph.edges.begin(), graph.edges.end(), [node, socket]( const can::Edge& edge ) { return edge.to.node == node && edge.to.socket == socket; } );
}

// Adds the sync group members of a loaded network and of the networks it plays; stack ends the recursion at reference
// cycles, which are reported separately
template <typename Resolve>
void CollectReferencedSyncGroupMembers( const can::Networks& file, uint32_t networkIndex, const std::string& prefix, const Resolve& resolve, std::vector<const can::NetworkData*>& stack, std::vector<detail::SyncGroupMember>& members ) // NOLINT(misc-no-recursion): bounded by the cycle check
{
	const auto& data = file.networks[networkIndex];
	if( std::find( stack.begin(), stack.end(), &data ) != stack.end() )
	{
		return;
	}
	stack.push_back( &data );
	for( uint32_t g = 0; g < data.graphs.size(); ++g )
	{
		const auto& graph = data.graphs[g];
		for( uint32_t n = 0; n < graph.nodes.size(); ++n )
		{
			const auto& node = graph.nodes[n];
			const auto nodePrefix = prefix + "graph " + std::to_string( g ) + ": " + detail::GetNodeTypeName( node.type ) + " #" + std::to_string( n ) + ": ";
			if( node.type == can::NodeType::AnimationSample )
			{
				const auto& sample = detail::GetNodeData<can::AnimationSampleNode>( graph, node );
				if( !sample.syncGroup.empty() )
				{
					members.push_back( { ToStdString( sample.syncGroup ), sample.syncRole, IsInputConnected( graph, n, 0 ), nodePrefix } );
				}
			}
			else if( node.type == can::NodeType::NetworkReference )
			{
				const auto& reference = detail::GetNodeData<can::NetworkReferenceNode>( graph, node );
				if( reference.embeddedNetwork != can::NO_INDEX && reference.embeddedNetwork < file.networks.size() )
				{
					CollectReferencedSyncGroupMembers( file, reference.embeddedNetwork, nodePrefix, resolve, stack, members );
				}
				else if( reference.assetIndex != can::NO_INDEX && reference.assetIndex < data.assets.size() )
				{
					const auto* networks = resolve( ToStdStringView( data.assets[reference.assetIndex].path ) );
					if( networks && !networks->networks.empty() )
					{
						CollectReferencedSyncGroupMembers( *networks, 0, nodePrefix, resolve, stack, members );
					}
				}
			}
		}
	}
	stack.pop_back();
}

detail::NodeShape GetNodeShape( const AnimationNode& node )
{
	detail::NodeShape shape;
	shape.type = node.type;
	if( const auto* settings = std::get_if<AnimationInterfaceSettings>( &node.settings ) )
	{
		shape.interfaceType = settings->type;
	}
	else if( const auto* settings = std::get_if<AnimationSwitchSettings>( &node.settings ) )
	{
		shape.poseInputCount = settings->poseInputCount;
	}
	else if( const auto* settings = std::get_if<AnimationRandomSwitchSettings>( &node.settings ) )
	{
		shape.poseInputCount = settings->poseInputCount;
	}
	else if( const auto* settings = std::get_if<AnimationExpressionSettings>( &node.settings ) )
	{
		shape.expressionInputCount = static_cast<uint32_t>( settings->inputNames.size() );
	}
	else if( const auto* settings = std::get_if<AnimationNetworkReferenceSettings>( &node.settings ) )
	{
		shape.referenceInputCount = static_cast<uint32_t>( settings->inputs.size() );
	}
	return shape;
}

// True if the file starts with the given signature
bool HasSignature( const std::vector<uint8_t>& file, uint32_t expected )
{
	uint32_t signature = 0;
	if( file.size() < sizeof( signature ) )
	{
		return false;
	}
	std::memcpy( &signature, file.data(), sizeof( signature ) );
	return signature == expected;
}

// True if the file starts with the CAN file signature
bool IsCanFile( const std::vector<uint8_t>& file )
{
	return HasSignature( file, can::FILE_SIGNATURE );
}

// Returns the paths of the external CAN files referenced by the networks of a file
std::vector<std::string> GetNetworkDependencies( const can::Networks& networks )
{
	std::vector<std::string> paths;
	for( const auto& network : networks.networks )
	{
		for( const auto& graph : network.graphs )
		{
			for( const auto& reference : graph.networkReferenceNodes )
			{
				if( reference.assetIndex != can::NO_INDEX )
				{
					paths.push_back( ToStdString( network.assets[reference.assetIndex].path ) );
				}
			}
		}
	}
	return paths;
}

bool HasParameter( const can::NetworkData& data, std::string_view name )
{
	return std::any_of( data.parameters.begin(), data.parameters.end(), [name]( const can::Parameter& parameter ) { return ToStdStringView( parameter.name ) == name; } );
}

void ValidateRandomWeights( const AnimationRandomSwitchSettings& settings, const std::string& prefix, std::vector<std::string>& errors )
{
	if( settings.weights.empty() )
	{
		return;
	}
	if( settings.weights.size() != settings.poseInputCount )
	{
		errors.push_back( prefix + "number of random weights doesn't match the number of pose inputs" );
	}
	else if( std::accumulate( settings.weights.begin(), settings.weights.end(), 0.f ) <= 0.f )
	{
		errors.push_back( prefix + "random weights must not all be zero" );
	}
}

void ValidateBoneMask( const cmf::Skeleton* skeleton, const AnimationNamedBoneWeightsSettings& settings, const std::string& prefix, std::vector<std::string>& warnings )
{
	if( settings.maskName.empty() )
	{
		warnings.push_back( prefix + "no bone mask is set" );
	}
	else if( skeleton && !detail::FindBoneMask( *skeleton, settings.maskName ) )
	{
		warnings.push_back( prefix + "bone mask '" + settings.maskName + "' not found in the skeleton" );
	}
}

void ValidateBoneWeights( const cmf::Skeleton* skeleton, const AnimationBoneWeightsSettings& settings, const std::string& prefix, std::vector<std::string>& warnings )
{
	if( !skeleton )
	{
		return;
	}
	for( const auto& weight : settings.weights )
	{
		if( detail::FindBone( *skeleton, weight.bone ) == can::NO_INDEX )
		{
			warnings.push_back( prefix + "bone '" + weight.bone + "' not found in the skeleton" );
		}
	}
}

AnimationNodeSettings CreateSettings( AnimationNodeType type )
{
	// Every node type needs a case; there is deliberately no default case
	switch( type )
	{
	case AnimationNodeType::Output:
	case AnimationNodeType::SubgraphInput:
		return AnimationInterfaceSettings{};
	case AnimationNodeType::Parameter:
		return AnimationParameterSettings{};
	case AnimationNodeType::AnimationSample:
		return AnimationSampleSettings{};
	case AnimationNodeType::Switch:
		return AnimationSwitchSettings{};
	case AnimationNodeType::RandomSwitch:
		return AnimationRandomSwitchSettings{};
	case AnimationNodeType::NamedBoneWeights:
		return AnimationNamedBoneWeightsSettings{};
	case AnimationNodeType::BoneWeights:
		return AnimationBoneWeightsSettings{};
	case AnimationNodeType::Expression:
		return AnimationExpressionSettings{};
	case AnimationNodeType::StateMachine:
		return AnimationStateMachineSettings{};
	case AnimationNodeType::NetworkReference:
		return AnimationNetworkReferenceSettings{};
	case AnimationNodeType::Blend1D:
		return AnimationBlend1DSettings{};
	case AnimationNodeType::Blend2D:
		return AnimationBlend2DSettings{};
	case AnimationNodeType::AdditiveBlend1D:
		return AnimationAdditiveBlend1DSettings{};
	case AnimationNodeType::AdditiveBlend2D:
		return AnimationAdditiveBlend2DSettings{};
	case AnimationNodeType::AdditiveBlend:
		return AnimationAdditiveBlendSettings{};
	case AnimationNodeType::RuntimeAnimation:
		return AnimationRuntimeAnimationSettings{};
	case AnimationNodeType::RestPose:
	case AnimationNodeType::Blend:
	case AnimationNodeType::Subgraph:
		break;
	}
	return std::monostate{};
}

// True for the settings of the blend space nodes: Blend1D, Blend2D, AdditiveBlend1D and AdditiveBlend2D
template <typename T>
constexpr bool IS_BLEND_SPACE_SETTINGS = std::is_same_v<T, AnimationBlend1DSettings> || std::is_same_v<T, AnimationBlend2DSettings> || std::is_same_v<T, AnimationAdditiveBlend1DSettings> || std::is_same_v<T, AnimationAdditiveBlend2DSettings>;

// True for the settings of the one-dimensional blend space nodes: Blend1D and AdditiveBlend1D
template <typename T>
constexpr bool IS_BLEND_1D_SETTINGS = std::is_same_v<T, AnimationBlend1DSettings> || std::is_same_v<T, AnimationAdditiveBlend1DSettings>;

// Calls visitor with each animation asset path of a node: the asset of an AnimationSample node or the assets of the
// animations of a blend space node, once per reference. Empty paths are skipped.
template <typename Visitor>
void ForEachAnimationAsset( const AnimationNode& node, const Visitor& visitor )
{
	std::visit(
		[&visitor]( const auto& settings ) {
			using Settings = std::decay_t<decltype( settings )>;
			if constexpr( std::is_same_v<Settings, AnimationSampleSettings> )
			{
				if( !settings.assetPath.empty() )
				{
					visitor( settings.assetPath );
				}
			}
			else if constexpr( IS_BLEND_SPACE_SETTINGS<Settings> )
			{
				for( const auto& entry : settings.entries )
				{
					if( !entry.assetPath.empty() )
					{
						visitor( entry.assetPath );
					}
				}
			}
		},
		node.settings );
}

// Returns an error message if the enumerations of the settings of a blend space node are invalid, otherwise an empty
// string
template <typename Settings>
std::string ValidateBlendSpaceEnums( const Settings& settings )
{
	if constexpr( IS_BLEND_1D_SETTINGS<Settings> )
	{
		if( !can::IsDefinedBlendSmoothing( settings.smoothing ) )
		{
			return "Invalid smoothing mode";
		}
	}
	else
	{
		if( !can::IsDefinedBlendSmoothing( settings.smoothingX ) || !can::IsDefinedBlendSmoothing( settings.smoothingY ) )
		{
			return "Invalid smoothing mode";
		}
		if( !can::IsDefinedBlend2DMode( settings.mode ) )
		{
			return "Invalid blend mode";
		}
	}
	if constexpr( std::is_same_v<Settings, AnimationAdditiveBlend1DSettings> || std::is_same_v<Settings, AnimationAdditiveBlend2DSettings> )
	{
		if( !can::IsDefinedAdditiveSpace( settings.additiveSpace ) )
		{
			return "Invalid additive space";
		}
		for( const auto& entry : settings.entries )
		{
			if( !can::IsDefinedAdditiveBasePose( entry.basePose ) )
			{
				return "Invalid base pose";
			}
		}
	}
	return {};
}

// Returns the name of the x or y input of a blend space node
template <typename Settings>
std::string GetBlendSpaceInputName( const Settings& settings, uint32_t socket )
{
	if constexpr( IS_BLEND_1D_SETTINGS<Settings> )
	{
		return settings.inputName.empty() ? detail::BLEND_1D_DEFAULT_INPUT_NAME : settings.inputName;
	}
	else
	{
		const bool isX = socket == detail::BLEND_2D_X_INPUT;
		const auto& name = isX ? settings.inputNameX : settings.inputNameY;
		if( name.empty() )
		{
			return isX ? detail::BLEND_1D_DEFAULT_INPUT_NAME : detail::BLEND_2D_DEFAULT_Y_INPUT_NAME;
		}
		return name;
	}
}

// Returns the network path of a NetworkReference node, or nullptr for other nodes
const std::string* GetNetworkPath( const AnimationNode& node )
{
	const auto* settings = std::get_if<AnimationNetworkReferenceSettings>( &node.settings );
	return settings && !settings->networkPath.empty() ? &settings->networkPath : nullptr;
}

const AnimationInterfaceSettings& GetInterface( const AnimationNode& node )
{
	return std::get<AnimationInterfaceSettings>( node.settings );
}

std::string GetNodeLabel( const AnimationNode& node, AnimationNodeId id )
{
	std::string label = std::string( detail::GetNodeTypeName( node.type ) ) + " #" + std::to_string( id.index );
	if( !node.name.empty() )
	{
		label += " '" + node.name + "'";
	}
	return label;
}

std::string GetStateLabel( const AnimationStateMachineSettings& settings, uint32_t state )
{
	if( state >= settings.stateNames.size() )
	{
		return "state #" + std::to_string( state );
	}
	const auto& name = settings.stateNames[state];
	return "state #" + std::to_string( state ) + ( name.empty() ? std::string() : " '" + name + "'" );
}

/** Adds the graphs nested in a node, the graph of a Subgraph node or the state graphs of a StateMachine node, with their
* names for problem reports. */
void AddNestedGraphs( const GraphImpl& graph, AnimationNodeId id, const std::string& graphName, std::vector<std::pair<const GraphImpl*, std::string>>& graphs )
{
	const auto nodeName = graphName + "/" + GetNodeLabel( *graph.GetNode( id ), id );
	if( const auto* subgraph = graph.GetSubgraph( id ) )
	{
		graphs.emplace_back( subgraph, nodeName );
	}
	if( const auto* stateMachine = graph.GetSettings<AnimationStateMachineSettings>( id ) )
	{
		for( uint32_t state = 0; state < stateMachine->stateNames.size(); ++state )
		{
			graphs.emplace_back( graph.GetStateGraph( id, state ), nodeName + "/" + GetStateLabel( *stateMachine, state ) );
		}
	}
}

ValidationResult ParseExpression( const std::string& expression, const std::vector<std::string>& inputNames )
{
	std::vector<CcpParser::Variable> variables;
	variables.reserve( inputNames.size() );
	for( size_t i = 0; i < inputNames.size(); ++i )
	{
		variables.push_back( { inputNames[i].c_str(), 0, static_cast<CcpParser::OffsetType>( i * sizeof( float ) ) } );
	}
	std::array<CcpParser::VariableView, 1> variableViews;
	variableViews[0] = variables;
	CcpParser::Externals externals;
	externals.variables.data = variableViews.data();
	externals.variables.count = variableViews.size();

	CcpParser::Program program;
	const auto result = CcpParser::Parse( expression.c_str(), externals, program );
	if( !result )
	{
		return Error( "Invalid expression: " + CcpParser::ToString( result, expression.c_str() ) );
	}
	return Ok();
}

std::vector<std::string> GetParameterNames( const std::vector<AnimationParameter>& parameters )
{
	std::vector<std::string> names;
	names.reserve( parameters.size() );
	for( const auto& parameter : parameters )
	{
		names.push_back( parameter.name );
	}
	return names;
}

void ResizeInputConstants( AnimationNode& node, uint32_t inputCount )
{
	node.inputConstants.resize( inputCount, 0.f );
}

// Calls visitor for the graph and all its subgraphs and state graphs, depth first
template <typename Graph, typename Visitor>
void ForEachGraph( Graph& root, const Visitor& visitor )
{
	std::vector<Graph*> stack = { &root };
	while( !stack.empty() )
	{
		Graph* graph = stack.back();
		stack.pop_back();
		visitor( *graph );
		for( const auto id : graph->GetNodes() )
		{
			if( auto* subgraph = graph->GetSubgraph( id ) )
			{
				stack.push_back( subgraph );
			}
			if( const auto* settings = graph->template GetSettings<AnimationStateMachineSettings>( id ) )
			{
				for( uint32_t state = 0; state < settings->stateNames.size(); ++state )
				{
					stack.push_back( graph->GetStateGraph( id, state ) );
				}
			}
		}
	}
}

// The nodes that contribute to the output of a network: the Output node of the root graph, the Output nodes of the
// state graphs of used StateMachine nodes, the interface nodes of the subgraphs of used Subgraph nodes, and the nodes
// connected to the inputs of used nodes. Graphs of used Subgraph and StateMachine nodes are used, even without used
// nodes. Unused nodes are not saved or validated.
class UsedNodes
{
public:
	explicit UsedNodes( const GraphImpl& root )
	{
		std::vector<std::pair<const GraphImpl*, std::vector<AnimationNodeId>>> pending;
		pending.emplace_back( &root, GetOutputs( root ) );
		while( !pending.empty() )
		{
			auto [graph, stack] = std::move( pending.back() );
			pending.pop_back();
			auto& used = m_nodes[graph];
			while( !stack.empty() )
			{
				const auto id = stack.back();
				stack.pop_back();
				if( !used.insert( id.index ).second )
				{
					continue;
				}
				for( const auto& edge : graph->GetEdges() )
				{
					if( edge.to.node == id )
					{
						stack.push_back( edge.from.node );
					}
				}
				if( const auto* subgraph = graph->GetSubgraph( id ) )
				{
					auto interfaceNodes = subgraph->GetInterfaceInputs();
					const auto& outputs = subgraph->GetInterfaceOutputs();
					interfaceNodes.insert( interfaceNodes.end(), outputs.begin(), outputs.end() );
					pending.emplace_back( subgraph, std::move( interfaceNodes ) );
				}
				if( const auto* stateMachine = graph->GetSettings<AnimationStateMachineSettings>( id ) )
				{
					for( uint32_t state = 0; state < stateMachine->stateNames.size(); ++state )
					{
						const auto* stateGraph = graph->GetStateGraph( id, state );
						pending.emplace_back( stateGraph, GetOutputs( *stateGraph ) );
					}
				}
			}
		}
	}

	[[nodiscard]] bool IsUsed( const GraphImpl& graph, AnimationNodeId node ) const
	{
		const auto it = m_nodes.find( &graph );
		return it != m_nodes.end() && it->second.count( node.index ) != 0;
	}

private:
	/** Slot indices of the used nodes of each used graph. */
	std::map<const GraphImpl*, std::set<uint32_t>> m_nodes;

	static std::vector<AnimationNodeId> GetOutputs( const GraphImpl& graph )
	{
		const auto output = graph.GetOutputNode();
		return output.IsSet() ? std::vector<AnimationNodeId>{ output } : std::vector<AnimationNodeId>{};
	}
};
}

// AnimationGraphBuilder

GraphImpl::AnimationGraphBuilderImpl( NetworkImpl& network, GraphImpl* parent, AnimationNodeId ownerNode, bool hasInterface ) :
	m_network( &network ),
	m_parent( parent ),
	m_ownerNode( ownerNode ),
	m_hasInterface( hasInterface ),
	m_facade( *this )
{
}

AnimationGraphBuilder& GraphImpl::GetFacade()
{
	return m_facade;
}

const AnimationGraphBuilder& GraphImpl::GetFacade() const
{
	return m_facade;
}

GraphImpl::Slot* GraphImpl::FindSlot( AnimationNodeId node )
{
	if( node.index >= m_slots.size() )
	{
		return nullptr;
	}
	auto& slot = m_slots[node.index];
	return slot.alive && slot.generation == node.generation ? &slot : nullptr;
}

const GraphImpl::Slot* GraphImpl::FindSlot( AnimationNodeId node ) const
{
	return const_cast<GraphImpl*>( this )->FindSlot( node ); // NOLINT(cppcoreguidelines-pro-type-const-cast): shares the non-const lookup; the result is returned as const
}

GraphImpl::Slot* GraphImpl::FindSlot( AnimationNodeId node, AnimationNodeType type, ValidationResult& result )
{
	auto* slot = FindSlot( node );
	if( !slot )
	{
		result = Error( "Invalid node handle" );
		return nullptr;
	}
	if( slot->node.type != type )
	{
		result = Error( "Operation requires a " + std::string( detail::GetNodeTypeName( type ) ) + " node, got " + GetNodeLabel( slot->node, node ) );
		return nullptr;
	}
	result = Ok();
	return slot;
}

AnimationNodeId GraphImpl::AddNode( AnimationNodeType type )
{
	if( type == AnimationNodeType::SubgraphInput && !m_hasInterface )
	{
		return {};
	}
	if( type == AnimationNodeType::Output && !m_hasInterface && GetOutputNode().IsSet() )
	{
		return {};
	}

	const AnimationNodeId id = { static_cast<uint32_t>( m_slots.size() ), 0 };
	auto& slot = m_slots.emplace_back();
	slot.alive = true;
	slot.node.type = type;
	slot.node.settings = CreateSettings( type );

	if( type == AnimationNodeType::Subgraph )
	{
		slot.subgraph = std::unique_ptr<GraphImpl>( new GraphImpl( *m_network, this, id, true ) );
	}
	else if( type == AnimationNodeType::SubgraphInput )
	{
		m_interfaceInputs.push_back( id );
	}
	else if( type == AnimationNodeType::Output )
	{
		m_interfaceOutputs.push_back( id );
	}
	ResizeInputConstants( slot.node, GetInputCount( id ) );
	for( uint32_t socket = 0; socket < slot.node.inputConstants.size(); ++socket )
	{
		slot.node.inputConstants[socket] = detail::GetDefaultInputConstant( type, socket );
	}

	if( m_hasInterface && ( type == AnimationNodeType::SubgraphInput || type == AnimationNodeType::Output ) )
	{
		// The owner Subgraph node got a new socket
		auto* owner = m_parent->FindSlot( m_ownerNode );
		ResizeInputConstants( owner->node, m_parent->GetInputCount( m_ownerNode ) );
	}
	MarkModified();
	return id;
}

bool GraphImpl::RemoveNode( AnimationNodeId node )
{
	auto* slot = FindSlot( node );
	if( !slot )
	{
		return false;
	}

	RemoveEdgesIf( [node]( const AnimationEdge& edge ) { return edge.from.node == node || edge.to.node == node; } );

	ForEachAnimationAsset( slot->node, [this]( const std::string& assetPath ) { m_network->ReleaseAsset( assetPath ); } );
	if( const auto* networkPath = GetNetworkPath( slot->node ) )
	{
		m_network->ReleaseNetwork( *networkPath );
	}
	ForEachChildGraph( *slot, []( GraphImpl& graph ) { graph.ReleaseAssets(); } );

	for( const bool input : { true, false } )
	{
		auto& interfaceSockets = input ? m_interfaceInputs : m_interfaceOutputs;
		auto it = std::find( interfaceSockets.begin(), interfaceSockets.end(), node );
		if( it != interfaceSockets.end() )
		{
			const auto socket = static_cast<uint32_t>( it - interfaceSockets.begin() );
			interfaceSockets.erase( it );
			if( m_hasInterface )
			{
				OnInterfaceSocketRemoved( input, socket );
			}
		}
	}

	slot->alive = false;
	++slot->generation;
	slot->node = {};
	slot->subgraph.reset();
	slot->states.clear();
	MarkModified();
	return true;
}

bool GraphImpl::IsValid( AnimationNodeId node ) const
{
	return FindSlot( node ) != nullptr;
}

std::vector<AnimationNodeId> GraphImpl::GetNodes() const
{
	std::vector<AnimationNodeId> result;
	for( uint32_t i = 0; i < m_slots.size(); ++i )
	{
		if( m_slots[i].alive )
		{
			result.push_back( { i, m_slots[i].generation } );
		}
	}
	return result;
}

const AnimationNode* GraphImpl::GetNode( AnimationNodeId node ) const
{
	const auto* slot = FindSlot( node );
	return slot ? &slot->node : nullptr;
}

AnimationNodeId GraphImpl::GetOutputNode() const
{
	return m_interfaceOutputs.empty() ? AnimationNodeId{} : m_interfaceOutputs.front();
}

const std::vector<AnimationNodeId>& GraphImpl::GetInterfaceInputs() const
{
	return m_interfaceInputs;
}

const std::vector<AnimationNodeId>& GraphImpl::GetInterfaceOutputs() const
{
	return m_interfaceOutputs;
}

const GraphImpl* GraphImpl::GetParent() const
{
	return m_parent;
}

bool GraphImpl::HasInterface() const
{
	return m_hasInterface;
}

const NetworkImpl& GraphImpl::GetNetwork() const
{
	return *m_network;
}

ValidationResult GraphImpl::SetNodeName( AnimationNodeId node, std::string_view name )
{
	auto* slot = FindSlot( node );
	if( !slot )
	{
		return Error( "Invalid node handle" );
	}
	slot->node.name = name;
	MarkModified();
	return Ok();
}

uint32_t GraphImpl::GetInputCount( AnimationNodeId node ) const
{
	const auto* slot = FindSlot( node );
	if( !slot )
	{
		return 0;
	}
	if( slot->node.type == AnimationNodeType::Subgraph )
	{
		return static_cast<uint32_t>( slot->subgraph->m_interfaceInputs.size() );
	}
	return detail::GetInputCount( GetNodeShape( slot->node ) );
}

uint32_t GraphImpl::GetOutputCount( AnimationNodeId node ) const
{
	const auto* slot = FindSlot( node );
	if( !slot )
	{
		return 0;
	}
	if( slot->node.type == AnimationNodeType::Subgraph )
	{
		return static_cast<uint32_t>( slot->subgraph->m_interfaceOutputs.size() );
	}
	return detail::GetOutputCount( slot->node.type );
}

AnimationSocketType GraphImpl::GetSocketType( const Slot& slot, uint32_t socket, bool input )
{
	if( slot.node.type == AnimationNodeType::Subgraph )
	{
		const auto& graph = *slot.subgraph;
		const auto& interfaceNode = input ? graph.m_interfaceInputs[socket] : graph.m_interfaceOutputs[socket];
		return GetInterface( graph.FindSlot( interfaceNode )->node ).type;
	}
	return input ? detail::GetInputType( GetNodeShape( slot.node ), socket ) : detail::GetOutputType( GetNodeShape( slot.node ) );
}

AnimationSocketType GraphImpl::GetInputType( AnimationSocketRef input ) const
{
	return GetSocketType( *FindSlot( input.node ), input.socket, true );
}

AnimationSocketType GraphImpl::GetOutputType( AnimationSocketRef output ) const
{
	return GetSocketType( *FindSlot( output.node ), output.socket, false );
}

std::string GraphImpl::GetInputName( AnimationSocketRef input ) const
{
	const auto* slot = FindSlot( input.node );
	if( !slot || input.socket >= GetInputCount( input.node ) )
	{
		return {};
	}
	const auto& node = slot->node;
	switch( detail::GetNodeTypeInfo( node.type ).layout )
	{
	case detail::SocketLayout::Interface:
		// Only Output nodes have an input; the ones of the root graph and state graphs keep their fixed name
		return m_hasInterface ? GetInterface( node ).name : detail::GetInputName( GetNodeShape( node ), input.socket );
	case detail::SocketLayout::Subgraph: {
		const auto& graph = *slot->subgraph;
		return GetInterface( graph.FindSlot( graph.m_interfaceInputs[input.socket] )->node ).name;
	}
	case detail::SocketLayout::Expression:
		return std::get<AnimationExpressionSettings>( node.settings ).inputNames[input.socket];
	case detail::SocketLayout::NetworkReference:
		return std::get<AnimationNetworkReferenceSettings>( node.settings ).inputs[input.socket].name;
	case detail::SocketLayout::Fixed:
		if( input.socket < detail::GetBlendSpaceDimensions( node.type ) )
		{
			return std::visit(
				[&input]( const auto& settings ) -> std::string {
					if constexpr( IS_BLEND_SPACE_SETTINGS<std::decay_t<decltype( settings )>> )
					{
						return GetBlendSpaceInputName( settings, input.socket );
					}
					else
					{
						return {};
					}
				},
				node.settings );
		}
		return detail::GetInputName( GetNodeShape( node ), input.socket );
	case detail::SocketLayout::Switch:
		return detail::GetInputName( GetNodeShape( node ), input.socket );
	}
	return {};
}

AnimationValueKind GraphImpl::GetInputValueKind( AnimationSocketRef input ) const
{
	const auto* slot = FindSlot( input.node );
	if( !slot || input.socket >= GetInputCount( input.node ) || slot->node.type == AnimationNodeType::Subgraph )
	{
		return AnimationValueKind::Number;
	}
	return static_cast<AnimationValueKind>( detail::GetInputValueKind( GetNodeShape( slot->node ), input.socket ) );
}

std::string GraphImpl::GetOutputName( AnimationSocketRef output ) const
{
	const auto* slot = FindSlot( output.node );
	if( !slot || output.socket >= GetOutputCount( output.node ) )
	{
		return {};
	}
	switch( detail::GetNodeTypeInfo( slot->node.type ).layout )
	{
	case detail::SocketLayout::Interface:
		// Only SubgraphInput nodes have an output
		return GetInterface( slot->node ).name;
	case detail::SocketLayout::Subgraph: {
		const auto& graph = *slot->subgraph;
		return GetInterface( graph.FindSlot( graph.m_interfaceOutputs[output.socket] )->node ).name;
	}
	case detail::SocketLayout::Fixed:
	case detail::SocketLayout::Switch:
	case detail::SocketLayout::Expression:
	case detail::SocketLayout::NetworkReference:
		return detail::GetOutputName( slot->node.type );
	}
	return {};
}

bool GraphImpl::IsReachable( AnimationNodeId from, AnimationNodeId to ) const
{
	std::vector<AnimationNodeId> stack = { from };
	std::set<uint32_t> visited;
	while( !stack.empty() )
	{
		const auto node = stack.back();
		stack.pop_back();
		if( node == to )
		{
			return true;
		}
		if( !visited.insert( node.index ).second )
		{
			continue;
		}
		for( const auto& edge : m_edges )
		{
			if( edge.from.node == node )
			{
				stack.push_back( edge.to.node );
			}
		}
	}
	return false;
}

ValidationResult GraphImpl::Connect( AnimationSocketRef from, AnimationSocketRef to )
{
	if( !IsValid( from.node ) || !IsValid( to.node ) )
	{
		return Error( "Invalid node handle" );
	}
	if( from.socket >= GetOutputCount( from.node ) )
	{
		return Error( "Output socket " + std::to_string( from.socket ) + " doesn't exist" );
	}
	if( to.socket >= GetInputCount( to.node ) )
	{
		return Error( "Input socket " + std::to_string( to.socket ) + " doesn't exist" );
	}
	if( GetOutputType( from ) != GetInputType( to ) )
	{
		return Error( "Socket types don't match" );
	}
	if( GetConnection( to ) )
	{
		return Error( "Input socket is already connected" );
	}
	if( IsReachable( to.node, from.node ) )
	{
		return Error( "Connection would create a cycle" );
	}
	m_edges.push_back( { from, to } );
	MarkModified();
	return Ok();
}

bool GraphImpl::Disconnect( AnimationSocketRef to )
{
	auto it = std::find_if( m_edges.begin(), m_edges.end(), [to]( const AnimationEdge& edge ) { return edge.to == to; } );
	if( it == m_edges.end() )
	{
		return false;
	}
	m_edges.erase( it );
	MarkModified();
	return true;
}

std::optional<AnimationSocketRef> GraphImpl::GetConnection( AnimationSocketRef to ) const
{
	auto it = std::find_if( m_edges.begin(), m_edges.end(), [to]( const AnimationEdge& edge ) { return edge.to == to; } );
	if( it == m_edges.end() )
	{
		return std::nullopt;
	}
	return it->from;
}

const std::vector<AnimationEdge>& GraphImpl::GetEdges() const
{
	return m_edges;
}

ValidationResult GraphImpl::SetInputConstant( AnimationSocketRef input, float value )
{
	auto* slot = FindSlot( input.node );
	if( !slot )
	{
		return Error( "Invalid node handle" );
	}
	if( input.socket >= GetInputCount( input.node ) )
	{
		return Error( "Input socket " + std::to_string( input.socket ) + " doesn't exist" );
	}
	if( GetInputType( input ) != AnimationSocketType::Float )
	{
		return Error( "Constants can only be set on Float inputs" );
	}
	slot->node.inputConstants[input.socket] = value;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetAnimation( AnimationNodeId node, std::string_view assetPath, std::string_view animationName )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::AnimationSample, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationSampleSettings>( slot->node.settings );
	if( settings.assetPath != assetPath )
	{
		// Acquire first so that an asset shared with the old path isn't released and requested again
		std::string newPath( assetPath );
		if( !newPath.empty() )
		{
			m_network->AcquireAsset( newPath );
		}
		if( !settings.assetPath.empty() )
		{
			m_network->ReleaseAsset( settings.assetPath );
		}
		settings.assetPath = std::move( newPath );
	}
	settings.animationName = animationName;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetSyncGroup( AnimationNodeId node, std::string_view syncGroup )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::AnimationSample, result );
	if( !slot )
	{
		return result;
	}
	std::get<AnimationSampleSettings>( slot->node.settings ).syncGroup = syncGroup;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetSyncRole( AnimationNodeId node, AnimationSyncRole role )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::AnimationSample, result );
	if( !slot )
	{
		return result;
	}
	if( !can::IsDefinedSyncRole( role ) )
	{
		return Error( "Invalid sync role" );
	}
	std::get<AnimationSampleSettings>( slot->node.settings ).syncRole = role;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetNetworkReference( AnimationNodeId node, std::string_view networkPath )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::NetworkReference, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationNetworkReferenceSettings>( slot->node.settings );
	if( settings.networkPath != networkPath )
	{
		// Acquire first so that a network shared with the old path isn't released and requested again
		std::string newPath( networkPath );
		if( !newPath.empty() )
		{
			m_network->AcquireNetwork( newPath );
		}
		if( !settings.networkPath.empty() )
		{
			m_network->ReleaseNetwork( settings.networkPath );
		}
		settings.networkPath = std::move( newPath );
	}
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetReferenceInputs( AnimationNodeId node, std::vector<AnimationReferenceInput> inputs )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::NetworkReference, result );
	if( !slot )
	{
		return result;
	}
	std::set<std::string_view> uniqueNames;
	for( const auto& input : inputs )
	{
		if( input.name.empty() || !uniqueNames.insert( input.name ).second )
		{
			return Error( "Reference input names must be unique and not empty" );
		}
	}
	auto& settings = std::get<AnimationNetworkReferenceSettings>( slot->node.settings );
	const auto* network = m_network->GetReferencedNetwork( settings.networkPath );
	// Inputs keep their edges and constants by name
	std::vector<uint32_t> newSockets( settings.inputs.size(), can::NO_INDEX );
	std::vector<float> constants( inputs.size(), 0.f );
	for( uint32_t i = 0; i < inputs.size(); ++i )
	{
		const auto old = std::find_if( settings.inputs.begin(), settings.inputs.end(), [&inputs, i]( const AnimationReferenceInput& input ) { return input.name == inputs[i].name; } );
		if( old != settings.inputs.end() )
		{
			const auto oldSocket = static_cast<uint32_t>( old - settings.inputs.begin() );
			newSockets[oldSocket] = i;
			constants[i] = slot->node.inputConstants[oldSocket];
		}
		else if( network != nullptr )
		{
			const auto& parameters = network->parameters;
			const auto* parameter = std::find_if( parameters.begin(), parameters.end(), [&inputs, i]( const can::Parameter& candidate ) { return ToStdStringView( candidate.name ) == inputs[i].name; } );
			constants[i] = parameter != parameters.end() ? parameter->defaultValue : 0.f;
		}
	}
	RemoveEdgesIf( [node, &newSockets]( const AnimationEdge& edge ) { return edge.to.node == node && newSockets[edge.to.socket] == can::NO_INDEX; } );
	for( auto& edge : m_edges )
	{
		if( edge.to.node == node )
		{
			edge.to.socket = newSockets[edge.to.socket];
		}
	}
	settings.inputs = std::move( inputs );
	slot->node.inputConstants = std::move( constants );
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::RefreshReferenceInputs( AnimationNodeId node )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::NetworkReference, result );
	if( !slot )
	{
		return result;
	}
	const auto& settings = std::get<AnimationNetworkReferenceSettings>( slot->node.settings );
	const auto* network = m_network->GetReferencedNetwork( settings.networkPath );
	if( network == nullptr )
	{
		return Error( "The referenced network is not loaded" );
	}
	std::vector<AnimationReferenceInput> inputs;
	for( const auto& parameter : network->parameters )
	{
		AnimationReferenceInput input;
		input.name = ToStdString( parameter.name );
		const auto old = std::find_if( settings.inputs.begin(), settings.inputs.end(), [&input]( const AnimationReferenceInput& candidate ) { return candidate.name == input.name; } );
		input.overridden = old != settings.inputs.end() && old->overridden;
		inputs.push_back( std::move( input ) );
	}
	return SetReferenceInputs( node, std::move( inputs ) );
}

ValidationResult GraphImpl::SetReferenceInputOverridden( AnimationSocketRef input, bool overridden )
{
	ValidationResult result;
	auto* slot = FindSlot( input.node, AnimationNodeType::NetworkReference, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationNetworkReferenceSettings>( slot->node.settings );
	if( input.socket >= settings.inputs.size() )
	{
		return Error( "Input socket " + std::to_string( input.socket ) + " doesn't exist" );
	}
	settings.inputs[input.socket].overridden = overridden;
	MarkModified();
	return Ok();
}

bool GraphImpl::AreReferenceInputsOutOfDate( AnimationNodeId node ) const
{
	const auto* settings = GetSettings<AnimationNetworkReferenceSettings>( node );
	const auto* network = settings ? m_network->GetReferencedNetwork( settings->networkPath ) : nullptr;
	if( network == nullptr )
	{
		return false;
	}
	const auto& parameters = network->parameters;
	if( parameters.size() != settings->inputs.size() )
	{
		return true;
	}
	for( size_t i = 0; i < parameters.size(); ++i )
	{
		if( ToStdStringView( parameters[i].name ) != settings->inputs[i].name )
		{
			return true;
		}
	}
	return false;
}

ValidationResult GraphImpl::SetBlend1D( AnimationNodeId node, AnimationBlend1DSettings settings )
{
	return SetBlendSpace( node, AnimationNodeType::Blend1D, std::move( settings ) );
}

ValidationResult GraphImpl::SetBlend2D( AnimationNodeId node, AnimationBlend2DSettings settings )
{
	return SetBlendSpace( node, AnimationNodeType::Blend2D, std::move( settings ) );
}

ValidationResult GraphImpl::SetAdditiveBlend( AnimationNodeId node, AnimationAdditiveBlendSettings settings )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::AdditiveBlend, result );
	if( !slot )
	{
		return result;
	}
	if( !can::IsDefinedAdditiveSpace( settings.additiveSpace ) )
	{
		return Error( "Invalid additive space" );
	}
	slot->node.settings = settings;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetAdditiveBlend1D( AnimationNodeId node, AnimationAdditiveBlend1DSettings settings )
{
	return SetBlendSpace( node, AnimationNodeType::AdditiveBlend1D, std::move( settings ) );
}

ValidationResult GraphImpl::SetAdditiveBlend2D( AnimationNodeId node, AnimationAdditiveBlend2DSettings settings )
{
	return SetBlendSpace( node, AnimationNodeType::AdditiveBlend2D, std::move( settings ) );
}

template <typename Settings>
ValidationResult GraphImpl::SetBlendSpace( AnimationNodeId node, AnimationNodeType type, Settings settings )
{
	ValidationResult result;
	auto* slot = FindSlot( node, type, result );
	if( !slot )
	{
		return result;
	}
	const auto error = ValidateBlendSpaceEnums( settings );
	if( !error.empty() )
	{
		return Error( error );
	}
	// Acquire first so that assets shared with the old entries aren't released and requested again
	ForEachAnimationAsset( AnimationNode{ type, {}, {}, settings }, [this]( const std::string& assetPath ) { m_network->AcquireAsset( assetPath ); } );
	ForEachAnimationAsset( slot->node, [this]( const std::string& assetPath ) { m_network->ReleaseAsset( assetPath ); } );
	slot->node.settings = std::move( settings );
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetPoseInputCount( AnimationNodeId node, uint32_t count )
{
	auto* slot = FindSlot( node );
	if( !slot || ( slot->node.type != AnimationNodeType::Switch && slot->node.type != AnimationNodeType::RandomSwitch ) )
	{
		return Error( "Operation requires a Switch or RandomSwitch node" );
	}
	if( count == 0 )
	{
		return Error( "Pose input count must be at least 1" );
	}
	const auto inputCount = detail::GetFirstSwitchPoseInput( slot->node.type ) + count;
	RemoveEdgesIf( [node, inputCount]( const AnimationEdge& edge ) { return edge.to.node == node && edge.to.socket >= inputCount; } );
	if( auto* settings = std::get_if<AnimationSwitchSettings>( &slot->node.settings ) )
	{
		settings->poseInputCount = count;
	}
	else
	{
		std::get<AnimationRandomSwitchSettings>( slot->node.settings ).poseInputCount = count;
	}
	ResizeInputConstants( slot->node, inputCount );
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetRandomWeights( AnimationNodeId node, std::vector<float> weights )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::RandomSwitch, result );
	if( !slot )
	{
		return result;
	}
	if( std::any_of( weights.begin(), weights.end(), []( float weight ) { return !( weight >= 0.f ); } ) )
	{
		return Error( "Random weights must not be negative" );
	}
	std::get<AnimationRandomSwitchSettings>( slot->node.settings ).weights = std::move( weights );
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetRerollOnActivate( AnimationNodeId node, bool reroll )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::RandomSwitch, result );
	if( !slot )
	{
		return result;
	}
	std::get<AnimationRandomSwitchSettings>( slot->node.settings ).rerollOnActivate = reroll;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetBoneMask( AnimationNodeId node, std::string_view maskName )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::NamedBoneWeights, result );
	if( !slot )
	{
		return result;
	}
	std::get<AnimationNamedBoneWeightsSettings>( slot->node.settings ).maskName = maskName;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetRuntimeAnimationName( AnimationNodeId node, std::string_view name )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::RuntimeAnimation, result );
	if( !slot )
	{
		return result;
	}
	std::get<AnimationRuntimeAnimationSettings>( slot->node.settings ).name = name;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetMaskCurveWeight( AnimationNodeId node, float weight )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::NamedBoneWeights, result );
	if( !slot )
	{
		return result;
	}
	std::get<AnimationNamedBoneWeightsSettings>( slot->node.settings ).curveWeight = weight;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetBoneWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::BoneWeights, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationBoneWeightsSettings>( slot->node.settings );
	settings.weights = std::move( weights );
	settings.defaultWeight = defaultWeight;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetCurveWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::BoneWeights, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationBoneWeightsSettings>( slot->node.settings );
	settings.curveWeights = std::move( weights );
	settings.curveDefaultWeight = defaultWeight;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetExpression( AnimationNodeId node, std::string_view expression, std::vector<std::string> inputNames )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::Expression, result );
	if( !slot )
	{
		return result;
	}
	std::set<std::string_view> uniqueNames;
	for( const auto& name : inputNames )
	{
		if( name.empty() || !uniqueNames.insert( name ).second )
		{
			return Error( "Expression input names must be unique and not empty" );
		}
	}
	std::string text( expression );
	auto variableNames = inputNames;
	detail::AddBuiltInVariable( variableNames, detail::NETWORK_TIME_VARIABLE );
	result = ParseExpression( text, variableNames );
	if( !result )
	{
		return result;
	}

	const auto inputCount = static_cast<uint32_t>( inputNames.size() );
	RemoveEdgesIf( [node, inputCount]( const AnimationEdge& edge ) { return edge.to.node == node && edge.to.socket >= inputCount; } );
	auto& settings = std::get<AnimationExpressionSettings>( slot->node.settings );
	settings.expression = std::move( text );
	settings.inputNames = std::move( inputNames );
	ResizeInputConstants( slot->node, inputCount );
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetParameter( AnimationNodeId node, uint32_t parameterIndex )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::Parameter, result );
	if( !slot )
	{
		return result;
	}
	if( parameterIndex >= m_network->GetParameters().size() )
	{
		return Error( "Parameter index " + std::to_string( parameterIndex ) + " is out of range" );
	}
	std::get<AnimationParameterSettings>( slot->node.settings ).parameterIndex = parameterIndex;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetInterfaceSocket( AnimationNodeId node, std::string_view name, AnimationSocketType type )
{
	auto* slot = FindSlot( node );
	if( !slot || ( slot->node.type != AnimationNodeType::SubgraphInput && slot->node.type != AnimationNodeType::Output ) )
	{
		return Error( "Operation requires a SubgraphInput or Output node" );
	}
	const bool input = slot->node.type == AnimationNodeType::SubgraphInput;
	if( !m_hasInterface && type != AnimationSocketType::Pose )
	{
		return Error( "The Output node of the root graph and state graphs must be a Pose" );
	}
	auto& settings = std::get<AnimationInterfaceSettings>( slot->node.settings );
	settings.name = name;
	if( settings.type != type )
	{
		settings.type = type;
		// Edges inside this graph that use the node's socket have the old type
		RemoveEdgesIf( [node]( const AnimationEdge& edge ) { return edge.from.node == node || edge.to.node == node; } );
		if( m_hasInterface )
		{
			const auto& sockets = input ? m_interfaceInputs : m_interfaceOutputs;
			const auto socket = static_cast<uint32_t>( std::find( sockets.begin(), sockets.end(), node ) - sockets.begin() );
			OnInterfaceSocketChanged( input, socket );
		}
	}
	MarkModified();
	return Ok();
}

GraphImpl* GraphImpl::GetSubgraph( AnimationNodeId node )
{
	auto* slot = FindSlot( node );
	return slot ? slot->subgraph.get() : nullptr;
}

const GraphImpl* GraphImpl::GetSubgraph( AnimationNodeId node ) const
{
	const auto* slot = FindSlot( node );
	return slot ? slot->subgraph.get() : nullptr;
}

uint32_t GraphImpl::AddState( AnimationNodeId node, std::string_view name )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return INVALID_INDEX;
	}
	auto& settings = std::get<AnimationStateMachineSettings>( slot->node.settings );
	settings.stateNames.emplace_back( name );
	slot->states.push_back( std::unique_ptr<GraphImpl>( new GraphImpl( *m_network, this, node, false ) ) );
	MarkModified();
	return static_cast<uint32_t>( settings.stateNames.size() - 1 );
}

ValidationResult GraphImpl::RemoveState( AnimationNodeId node, uint32_t state )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationStateMachineSettings>( slot->node.settings );
	if( state >= settings.stateNames.size() )
	{
		return Error( "State index " + std::to_string( state ) + " is out of range" );
	}
	slot->states[state]->ReleaseAssets();
	slot->states.erase( slot->states.begin() + state );
	settings.stateNames.erase( settings.stateNames.begin() + state );
	auto& transitions = settings.transitions;
	transitions.erase( std::remove_if( transitions.begin(), transitions.end(), [state]( const AnimationTransition& transition ) { return transition.fromState == state || transition.toState == state; } ), transitions.end() );
	for( auto& transition : transitions )
	{
		transition.fromState -= transition.fromState > state ? 1 : 0;
		transition.toState -= transition.toState > state ? 1 : 0;
	}
	if( settings.startState == state )
	{
		settings.startState = 0;
	}
	else if( settings.startState > state )
	{
		--settings.startState;
	}
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetStateName( AnimationNodeId node, uint32_t state, std::string_view name )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationStateMachineSettings>( slot->node.settings );
	if( state >= settings.stateNames.size() )
	{
		return Error( "State index " + std::to_string( state ) + " is out of range" );
	}
	settings.stateNames[state] = name;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetStartState( AnimationNodeId node, uint32_t state )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return result;
	}
	auto& settings = std::get<AnimationStateMachineSettings>( slot->node.settings );
	if( state >= settings.stateNames.size() )
	{
		return Error( "State index " + std::to_string( state ) + " is out of range" );
	}
	settings.startState = state;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::SetResumeOnActivate( AnimationNodeId node, bool resume )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return result;
	}
	std::get<AnimationStateMachineSettings>( slot->node.settings ).resumeOnActivate = resume;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::ValidateTransition( AnimationNodeId node, const AnimationTransition& transition ) const
{
	auto result = CheckTransition( node, transition );
	if( result && transition.condition == AnimationTransitionCondition::Expression && !transition.expression.empty() )
	{
		result = m_network->ParseTransitionExpression( transition.expression, nullptr );
	}
	if( result && transition.condition == AnimationTransitionCondition::Signal && !transition.expression.empty() )
	{
		const auto& signals = m_network->GetSignals();
		const auto* argumentNames = transition.signal < signals.size() ? &signals[transition.signal].argumentNames : nullptr;
		result = m_network->ParseTransitionExpression( transition.expression, argumentNames );
	}
	return result;
}

ValidationResult GraphImpl::CheckTransition( AnimationNodeId node, const AnimationTransition& transition ) const
{
	const auto* settings = GetSettings<AnimationStateMachineSettings>( node );
	if( !settings )
	{
		return Error( "Operation requires a StateMachine node" );
	}
	const auto stateCount = settings->stateNames.size();
	if( transition.fromState >= stateCount || transition.toState >= stateCount )
	{
		return Error( "Transition references an invalid state" );
	}
	if( !can::IsDefinedTransitionCondition( transition.condition ) )
	{
		return Error( "Invalid transition condition" );
	}
	if( transition.condition == AnimationTransitionCondition::Signal && transition.signal != can::NO_INDEX && transition.signal >= m_network->GetSignals().size() )
	{
		return Error( "Transition references an invalid signal" );
	}
	if( !( transition.duration >= 0.f ) )
	{
		return Error( "Transition duration must not be negative" );
	}
	if( !( transition.timeout >= 0.f ) )
	{
		return Error( "Transition timeout must not be negative" );
	}
	return Ok();
}

uint32_t GraphImpl::AddTransition( AnimationNodeId node, const AnimationTransition& transition )
{
	auto* slot = FindSlot( node );
	if( !slot || !CheckTransition( node, transition ) )
	{
		return INVALID_INDEX;
	}
	auto& transitions = std::get<AnimationStateMachineSettings>( slot->node.settings ).transitions;
	transitions.push_back( transition );
	MarkModified();
	return static_cast<uint32_t>( transitions.size() - 1 );
}

ValidationResult GraphImpl::SetTransition( AnimationNodeId node, uint32_t index, const AnimationTransition& transition )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return result;
	}
	auto& transitions = std::get<AnimationStateMachineSettings>( slot->node.settings ).transitions;
	if( index >= transitions.size() )
	{
		return Error( "Transition index " + std::to_string( index ) + " is out of range" );
	}
	result = CheckTransition( node, transition );
	if( !result )
	{
		return result;
	}
	transitions[index] = transition;
	MarkModified();
	return Ok();
}

ValidationResult GraphImpl::RemoveTransition( AnimationNodeId node, uint32_t index )
{
	ValidationResult result;
	auto* slot = FindSlot( node, AnimationNodeType::StateMachine, result );
	if( !slot )
	{
		return result;
	}
	auto& transitions = std::get<AnimationStateMachineSettings>( slot->node.settings ).transitions;
	if( index >= transitions.size() )
	{
		return Error( "Transition index " + std::to_string( index ) + " is out of range" );
	}
	transitions.erase( transitions.begin() + index );
	MarkModified();
	return Ok();
}

GraphImpl* GraphImpl::GetStateGraph( AnimationNodeId node, uint32_t state )
{
	auto* slot = FindSlot( node );
	return slot && state < slot->states.size() ? slot->states[state].get() : nullptr;
}

const GraphImpl* GraphImpl::GetStateGraph( AnimationNodeId node, uint32_t state ) const
{
	const auto* slot = FindSlot( node );
	return slot && state < slot->states.size() ? slot->states[state].get() : nullptr;
}

void GraphImpl::RemoveEdgesIf( const std::function<bool( const AnimationEdge& )>& predicate )
{
	m_edges.erase( std::remove_if( m_edges.begin(), m_edges.end(), predicate ), m_edges.end() );
}

void GraphImpl::OnInterfaceSocketRemoved( bool input, uint32_t socket )
{
	auto& parent = *m_parent;
	const auto owner = m_ownerNode;
	parent.RemoveEdgesIf( [owner, input, socket]( const AnimationEdge& edge ) {
		const auto& ref = input ? edge.to : edge.from;
		return ref.node == owner && ref.socket == socket;
	} );
	for( auto& edge : parent.m_edges )
	{
		auto& ref = input ? edge.to : edge.from;
		if( ref.node == owner && ref.socket > socket )
		{
			--ref.socket;
		}
	}
	if( input )
	{
		auto& constants = parent.FindSlot( owner )->node.inputConstants;
		constants.erase( constants.begin() + socket );
	}
}

void GraphImpl::OnInterfaceSocketChanged( bool input, uint32_t socket )
{
	const auto owner = m_ownerNode;
	m_parent->RemoveEdgesIf( [owner, input, socket]( const AnimationEdge& edge ) {
		const auto& ref = input ? edge.to : edge.from;
		return ref.node == owner && ref.socket == socket;
	} );
}

void GraphImpl::ReleaseAssets()
{
	ForEachGraph( *this, [this]( const GraphImpl& graph ) {
		for( const auto id : graph.GetNodes() )
		{
			const auto& node = *graph.GetNode( id );
			ForEachAnimationAsset( node, [this]( const std::string& assetPath ) { m_network->ReleaseAsset( assetPath ); } );
			if( const auto* networkPath = GetNetworkPath( node ) )
			{
				m_network->ReleaseNetwork( *networkPath );
			}
		}
	} );
}

void GraphImpl::CopyFrom( const GraphImpl& source ) // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs
{
	m_hasInterface = source.m_hasInterface;
	m_slots.clear();
	m_slots.resize( source.m_slots.size() );
	for( uint32_t i = 0; i < source.m_slots.size(); ++i )
	{
		const auto& from = source.m_slots[i];
		auto& to = m_slots[i];
		// Removed slots keep their generation, so that nodes added to them later get the same handles as in the source
		to.generation = from.generation;
		to.alive = from.alive;
		if( !from.alive )
		{
			continue;
		}
		to.node = from.node;
		const AnimationNodeId id = { i, from.generation };
		if( from.subgraph )
		{
			to.subgraph = std::unique_ptr<GraphImpl>( new GraphImpl( *m_network, this, id, true ) );
			to.subgraph->CopyFrom( *from.subgraph );
		}
		for( const auto& state : from.states )
		{
			to.states.push_back( std::unique_ptr<GraphImpl>( new GraphImpl( *m_network, this, id, false ) ) );
			to.states.back()->CopyFrom( *state );
		}
		ForEachAnimationAsset( to.node, [this]( const std::string& assetPath ) { m_network->AcquireAsset( assetPath ); } );
		if( const auto* networkPath = GetNetworkPath( to.node ) )
		{
			m_network->AcquireNetwork( *networkPath );
		}
	}
	m_edges = source.m_edges;
	m_interfaceInputs = source.m_interfaceInputs;
	m_interfaceOutputs = source.m_interfaceOutputs;
}

void GraphImpl::MarkModified()
{
	m_network->MarkModified();
}

// AnimationNetworkBuilder

NetworkImpl::AnimationNetworkBuilderImpl( AnimationNetworkBuilder& owner, AnimationAssetLoader& loader ) :
	m_loader( &loader ),
	m_aliveToken( std::make_shared<bool>( true ) ),
	m_rootGraph( new GraphImpl( *this, nullptr, {}, false ) ),
	m_owner( &owner )
{
}

const AnimationNetworkBuilder& NetworkImpl::GetFacade() const
{
	return *m_owner;
}

NetworkImpl::~AnimationNetworkBuilderImpl()
{
	// Ignore callbacks of requests that are still in flight
	m_aliveToken.reset();
	m_rootGraph.reset();
	for( const auto& [path, entry] : m_assets )
	{
		if( !entry.embedded )
		{
			ReleaseFromLoader( path, entry );
		}
	}
	for( const auto& [path, entry] : m_networks )
	{
		if( entry.requested )
		{
			m_loader->ReleaseNetwork( path );
		}
	}
}

void NetworkImpl::SetSkeleton( std::string_view assetPath, std::string_view skeletonName )
{
	if( m_skeletonPath != assetPath )
	{
		std::string newPath( assetPath );
		if( !newPath.empty() )
		{
			AcquireAsset( newPath );
		}
		if( !m_skeletonPath.empty() )
		{
			ReleaseAsset( m_skeletonPath );
		}
		m_skeletonPath = std::move( newPath );
	}
	m_skeletonName = skeletonName;
	MarkModified();
}

const std::string& NetworkImpl::GetSkeletonPath() const
{
	return m_skeletonPath;
}

const std::string& NetworkImpl::GetSkeletonName() const
{
	return m_skeletonName;
}

const Skeleton* NetworkImpl::GetSkeleton() const
{
	if( detail::IsCamPath( m_skeletonPath ) )
	{
		return nullptr;
	}
	const auto* data = GetAssetData( m_skeletonPath );
	return data ? detail::FindSkeleton( *data, m_skeletonName ) : nullptr;
}

ValidationResult NetworkImpl::EmbedAsset( std::string_view assetPath, std::vector<uint8_t> cmfFile )
{
	if( assetPath.empty() )
	{
		return Error( "Asset path must not be empty" );
	}
	if( IsCanFile( cmfFile ) )
	{
		return EmbedNetwork( std::string( assetPath ), std::move( cmfFile ) );
	}
	if( HasSignature( cmfFile, cam::FILE_SIGNATURE ) )
	{
		return Error( "CAM files can't be embedded" );
	}
	ValidationOptions options;
	options.validateCrc = true;
	options.validateHeader = true;
	options.validateMainData = true;
	auto result = ValidateFile( cmfFile.data(), cmfFile.size(), options );
	if( !result )
	{
		return Error( "Invalid CMF file: " + result.error );
	}

	EmbeddedAsset asset;
	asset.loaded = cmfFile;
	asset.file = std::move( cmfFile );
	const auto& header = *reinterpret_cast<const Header*>( asset.loaded.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the file was validated above
	auto& data = *reinterpret_cast<Data*>( asset.loaded.data() + header.sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): section 0 is the validated Data section
	OffsetsToPointers( data );
	asset.data = &data;

	const std::string path( assetPath );
	m_embeddedAssets[path] = std::move( asset );

	auto it = m_assets.find( path );
	if( it != m_assets.end() )
	{
		auto& entry = it->second;
		if( !entry.embedded )
		{
			ReleaseFromLoader( path, entry );
			entry.embedded = true;
		}
		// Invalidates callbacks of a loader request that may still be in flight
		entry.requestId = m_nextRequestId++;
		entry.state = AssetState::Loaded;
		entry.data = m_embeddedAssets[path].data;
		entry.markers = nullptr;
	}
	auto network = m_networks.find( path );
	if( network != m_networks.end() )
	{
		// The path is referenced as a network too; the embedded CMF file replaces the loaded one
		if( network->second.requested )
		{
			m_loader->ReleaseNetwork( path );
			network->second.requested = false;
		}
		LoadNetwork( path, network->second );
		UpdateReferencedNetworks();
	}
	MarkModified();
	return Ok();
}

ValidationResult NetworkImpl::EmbedNetwork( const std::string& assetPath, std::vector<uint8_t> file )
{
	auto result = detail::ValidateCanFile( file.data(), file.size() );
	if( !result )
	{
		return Error( "Invalid CAN file: " + result.error );
	}
	EmbeddedAsset asset;
	asset.loaded = file;
	asset.file = std::move( file );
	// The serializer copies the embedded networks, which needs pointers instead of offsets
	auto& networks = const_cast<can::Networks&>( detail::GetNetworks( asset.loaded.data() ) ); // NOLINT(cppcoreguidelines-pro-type-const-cast): the copy is owned by the builder and converted in place
	OffsetsToPointers( networks );
	asset.networks = &networks;
	m_embeddedAssets[assetPath] = std::move( asset );

	auto it = m_assets.find( assetPath );
	if( it != m_assets.end() )
	{
		// The path is referenced as a CMF file too, which it isn't anymore
		auto& entry = it->second;
		if( !entry.embedded )
		{
			ReleaseFromLoader( assetPath, entry );
			entry.embedded = true;
		}
		entry.requestId = m_nextRequestId++;
		entry.state = AssetState::Failed;
		entry.data = nullptr;
		entry.markers = nullptr;
	}
	auto network = m_networks.find( assetPath );
	if( network != m_networks.end() )
	{
		if( network->second.requested )
		{
			m_loader->ReleaseNetwork( assetPath );
			network->second.requested = false;
		}
		LoadNetwork( assetPath, network->second );
	}
	UpdateReferencedNetworks();
	MarkModified();
	return Ok();
}

bool NetworkImpl::RemoveEmbeddedAsset( std::string_view assetPath )
{
	auto embedded = m_embeddedAssets.find( assetPath );
	if( embedded == m_embeddedAssets.end() )
	{
		return false;
	}
	const std::string path( assetPath );
	m_embeddedAssets.erase( path );
	auto it = m_assets.find( path );
	if( it != m_assets.end() )
	{
		it->second.embedded = false;
		it->second.data = nullptr;
		RequestFromLoader( path, it->second );
	}
	auto network = m_networks.find( path );
	if( network != m_networks.end() )
	{
		LoadNetwork( path, network->second );
		UpdateReferencedNetworks();
	}
	MarkModified();
	return true;
}

std::vector<std::string> NetworkImpl::GetEmbeddedAssetPaths() const
{
	std::vector<std::string> result;
	result.reserve( m_embeddedAssets.size() );
	for( const auto& [path, asset] : m_embeddedAssets )
	{
		result.push_back( path );
	}
	return result;
}

const std::vector<uint8_t>* NetworkImpl::GetEmbeddedAsset( std::string_view assetPath ) const
{
	auto it = m_embeddedAssets.find( assetPath );
	return it == m_embeddedAssets.end() ? nullptr : &it->second.file;
}

void NetworkImpl::SetOwnPath( std::string_view assetPath )
{
	if( m_ownPath != assetPath )
	{
		m_ownPath = assetPath;
		MarkModified();
	}
}

const std::string& NetworkImpl::GetOwnPath() const
{
	return m_ownPath;
}

uint32_t NetworkImpl::AddParameter( const AnimationParameter& parameter )
{
	if( parameter.name.empty() || FindParameter( parameter.name ) != INVALID_PARAMETER || parameter.minValue > parameter.maxValue )
	{
		return INVALID_PARAMETER;
	}
	m_parameters.push_back( parameter );
	MarkModified();
	return static_cast<uint32_t>( m_parameters.size() - 1 );
}

ValidationResult NetworkImpl::SetParameter( uint32_t index, const AnimationParameter& parameter )
{
	if( index >= m_parameters.size() )
	{
		return Error( "Parameter index " + std::to_string( index ) + " is out of range" );
	}
	if( parameter.name.empty() )
	{
		return Error( "Parameter name must not be empty" );
	}
	const auto existing = FindParameter( parameter.name );
	if( existing != INVALID_PARAMETER && existing != index )
	{
		return Error( "Parameter '" + parameter.name + "' already exists" );
	}
	if( parameter.minValue > parameter.maxValue )
	{
		return Error( "Parameter minimum is larger than maximum" );
	}
	m_parameters[index] = parameter;
	MarkModified();
	return Ok();
}

ValidationResult NetworkImpl::RemoveParameter( uint32_t index )
{
	if( index >= m_parameters.size() )
	{
		return Error( "Parameter index " + std::to_string( index ) + " is out of range" );
	}
	if( IsParameterReferenced( index ) )
	{
		return Error( "Parameter '" + m_parameters[index].name + "' is used by a Parameter node" );
	}
	m_parameters.erase( m_parameters.begin() + index );
	ShiftParameterReferences( index );
	MarkModified();
	return Ok();
}

uint32_t NetworkImpl::AddSignal( const AnimationSignal& signal )
{
	if( !CheckSignal( INVALID_SIGNAL, signal ) )
	{
		return INVALID_SIGNAL;
	}
	m_signals.push_back( signal );
	MarkModified();
	return static_cast<uint32_t>( m_signals.size() - 1 );
}

ValidationResult NetworkImpl::SetSignal( uint32_t index, const AnimationSignal& signal )
{
	if( index >= m_signals.size() )
	{
		return Error( "Signal index " + std::to_string( index ) + " is out of range" );
	}
	auto result = CheckSignal( index, signal );
	if( !result )
	{
		return result;
	}
	m_signals[index] = signal;
	MarkModified();
	return Ok();
}

ValidationResult NetworkImpl::RemoveSignal( uint32_t index )
{
	if( index >= m_signals.size() )
	{
		return Error( "Signal index " + std::to_string( index ) + " is out of range" );
	}
	m_signals.erase( m_signals.begin() + index );
	ShiftSignalReferences( index );
	MarkModified();
	return Ok();
}

uint32_t NetworkImpl::FindSignal( std::string_view name ) const
{
	auto it = std::find_if( m_signals.begin(), m_signals.end(), [name]( const AnimationSignal& signal ) { return signal.name == name; } );
	return it == m_signals.end() ? INVALID_SIGNAL : static_cast<uint32_t>( it - m_signals.begin() );
}

const std::vector<AnimationSignal>& NetworkImpl::GetSignals() const
{
	return m_signals;
}

ValidationResult NetworkImpl::ValidateSignalExpression( const std::vector<std::string>& argumentNames, std::string_view expression ) const
{
	return ParseExpression( std::string( expression ), detail::GetExpressionVariableNames( argumentNames, GetParameterNames( m_parameters ), false ) );
}

ValidationResult NetworkImpl::CheckSignal( uint32_t index, const AnimationSignal& signal ) const
{
	if( signal.name.empty() )
	{
		return Error( "Signal name must not be empty" );
	}
	const auto existing = FindSignal( signal.name );
	if( existing != INVALID_SIGNAL && existing != index )
	{
		return Error( "Signal '" + signal.name + "' already exists" );
	}
	if( signal.argumentNames.size() > can::MAX_SIGNAL_ARGUMENTS )
	{
		return Error( "A signal has at most " + std::to_string( can::MAX_SIGNAL_ARGUMENTS ) + " arguments" );
	}
	std::set<std::string_view> uniqueNames;
	for( const auto& name : signal.argumentNames )
	{
		if( name.empty() || !uniqueNames.insert( name ).second )
		{
			return Error( "Signal argument names must be unique and not empty" );
		}
	}
	for( const auto& action : signal.actions )
	{
		if( !can::IsDefinedSignalActionType( action.type ) )
		{
			return Error( "Invalid signal action type" );
		}
		if( action.parameterIndex != can::NO_INDEX && action.parameterIndex >= m_parameters.size() )
		{
			return Error( "Parameter index " + std::to_string( action.parameterIndex ) + " is out of range" );
		}
	}
	return Ok();
}

void NetworkImpl::ValidateSignals( std::vector<std::string>& errors ) const
{
	for( const auto& signal : m_signals )
	{
		const auto signalPrefix = "Signal '" + signal.name + "': ";
		for( uint32_t i = 0; i < signal.actions.size(); ++i )
		{
			const auto& action = signal.actions[i];
			const auto prefix = signalPrefix + "action " + std::to_string( i ) + ": ";
			if( action.parameterIndex == can::NO_INDEX )
			{
				errors.push_back( prefix + "no parameter is set" );
			}
			if( action.expression.empty() )
			{
				errors.push_back( prefix + "no value is set" );
				continue;
			}
			const auto result = ValidateSignalExpression( signal.argumentNames, action.expression );
			if( !result )
			{
				errors.push_back( prefix + result.error );
			}
		}
	}
}

uint32_t NetworkImpl::FindParameter( std::string_view name ) const
{
	auto it = std::find_if( m_parameters.begin(), m_parameters.end(), [name]( const AnimationParameter& parameter ) { return parameter.name == name; } );
	return it == m_parameters.end() ? INVALID_PARAMETER : static_cast<uint32_t>( it - m_parameters.begin() );
}

const std::vector<AnimationParameter>& NetworkImpl::GetParameters() const
{
	return m_parameters;
}

bool NetworkImpl::SetMetadata( std::string_view key, std::string_view value )
{
	if( key.empty() )
	{
		return false;
	}
	auto it = m_metadata.find( key );
	if( it == m_metadata.end() )
	{
		m_metadata.emplace( key, value );
	}
	else if( it->second != value )
	{
		it->second = value;
	}
	else
	{
		return true;
	}
	MarkModified();
	return true;
}

bool NetworkImpl::RemoveMetadata( std::string_view key )
{
	auto it = m_metadata.find( key );
	if( it == m_metadata.end() )
	{
		return false;
	}
	m_metadata.erase( it );
	MarkModified();
	return true;
}

const std::map<std::string, std::string, std::less<>>& NetworkImpl::GetMetadata() const
{
	return m_metadata;
}

GraphImpl& NetworkImpl::GetRootGraph()
{
	return *m_rootGraph;
}

const GraphImpl& NetworkImpl::GetRootGraph() const
{
	return *m_rootGraph;
}

bool NetworkImpl::HasPendingAssets() const
{
	const auto pending = []( const auto& asset ) { return asset.second.state == AssetState::Pending; };
	return std::any_of( m_assets.begin(), m_assets.end(), pending ) || std::any_of( m_networks.begin(), m_networks.end(), pending );
}

std::vector<std::string> NetworkImpl::GetErrors() const
{
	std::vector<std::string> errors;
	CollectProblems( &errors, nullptr );
	return errors;
}

std::vector<std::string> NetworkImpl::GetWarnings() const
{
	std::vector<std::string> warnings;
	CollectProblems( nullptr, &warnings );
	return warnings;
}

void NetworkImpl::CollectProblems( std::vector<std::string>* errorsOut, std::vector<std::string>* warningsOut ) const
{
	std::vector<std::string> errors;
	std::vector<std::string> warnings;
	// Networks without a skeleton only animate scalar curves
	if( detail::IsCamPath( m_skeletonPath ) )
	{
		errors.push_back( "Skeleton asset '" + m_skeletonPath + "' is a CAM file; the skeleton must come from a CMF file" );
	}
	else if( !m_skeletonPath.empty() )
	{
		const auto& entry = m_assets.find( m_skeletonPath )->second;
		if( entry.state == AssetState::Failed )
		{
			errors.push_back( "Failed to load skeleton asset '" + m_skeletonPath + "'" );
		}
		else if( entry.state == AssetState::Loaded && !GetSkeleton() )
		{
			errors.push_back( "Skeleton '" + m_skeletonName + "' not found in '" + m_skeletonPath + "'" );
		}
	}
	if( !m_rootGraph->GetOutputNode().IsSet() )
	{
		errors.emplace_back( "The root graph has no Output node" );
	}
	// Unused nodes are not saved, so their problems don't matter
	const UsedNodes used( *m_rootGraph );
	std::vector<detail::SyncGroupMember> syncMembers;
	// Number of used RuntimeAnimation nodes with each name
	std::map<std::string, uint32_t, std::less<>> runtimeNames;
	std::vector<std::pair<const GraphImpl*, std::string>> graphs = { { m_rootGraph.get(), "root" } };
	while( !graphs.empty() )
	{
		const auto [graph, graphName] = graphs.back();
		graphs.pop_back();
		for( const auto id : graph->GetNodes() )
		{
			if( !used.IsUsed( *graph, id ) )
			{
				continue;
			}
			const auto label = graphName + ": " + GetNodeLabel( *graph->GetNode( id ), id );
			ValidateNode( *graph, id, label + ": ", errors, warnings );
			CollectSyncGroupMembers( *graph, id, label + ": ", syncMembers );
			if( const auto* runtime = graph->GetSettings<AnimationRuntimeAnimationSettings>( id ); runtime && !runtime->name.empty() )
			{
				++runtimeNames[runtime->name];
			}
			AddNestedGraphs( *graph, id, graphName, graphs );
		}
	}
	detail::ValidateSyncGroups( syncMembers, warnings );
	ValidateSignals( errors );
	for( const auto& [name, count] : runtimeNames )
	{
		if( count > 1 )
		{
			errors.push_back( "RuntimeAnimation name '" + name + "' is used by " + std::to_string( count ) + " nodes" );
		}
	}
	if( errorsOut != nullptr )
	{
		*errorsOut = std::move( errors );
	}
	if( warningsOut != nullptr )
	{
		*warningsOut = std::move( warnings );
	}
}

void NetworkImpl::CollectSyncGroupMembers( const GraphImpl& graph, AnimationNodeId id, const std::string& prefix, std::vector<detail::SyncGroupMember>& members ) const
{
	if( const auto* sample = graph.GetSettings<AnimationSampleSettings>( id ) )
	{
		if( !sample->syncGroup.empty() )
		{
			members.push_back( { sample->syncGroup, sample->syncRole, graph.GetConnection( { id, 0 } ).has_value(), prefix } );
		}
	}
	else if( const auto* reference = graph.GetSettings<AnimationNetworkReferenceSettings>( id ) )
	{
		const auto resolve = [this]( std::string_view path ) -> const can::Networks* {
			const auto it = m_networks.find( std::string( path ) );
			return it != m_networks.end() && it->second.state == AssetState::Loaded ? it->second.networks : nullptr;
		};
		if( const auto* networks = resolve( reference->networkPath ); networks && !networks->networks.empty() )
		{
			std::vector<const can::NetworkData*> stack;
			CollectReferencedSyncGroupMembers( *networks, 0, prefix + "network '" + reference->networkPath + "': ", resolve, stack, members );
		}
	}
}

bool NetworkImpl::IsReady() const
{
	return !HasPendingAssets() && GetErrors().empty();
}

const cmf::Data* NetworkImpl::GetAssetData( std::string_view assetPath ) const
{
	auto it = m_assets.find( assetPath );
	if( it == m_assets.end() || it->second.state != AssetState::Loaded )
	{
		return nullptr;
	}
	return it->second.data;
}

const cam::MarkerFile* NetworkImpl::GetAssetMarkers( std::string_view assetPath ) const
{
	auto it = m_assets.find( assetPath );
	if( it == m_assets.end() || it->second.state != AssetState::Loaded )
	{
		return nullptr;
	}
	return it->second.markers;
}

const Animation* NetworkImpl::GetAnimation( std::string_view assetPath, std::string_view animationName ) const
{
	const auto* data = GetAssetData( assetPath );
	if( data == nullptr )
	{
		return nullptr;
	}
	return detail::FindAnimation( *data, animationName );
}

const can::NetworkData* NetworkImpl::GetReferencedNetwork( std::string_view networkPath ) const
{
	auto it = m_networks.find( networkPath );
	if( it == m_networks.end() || it->second.state != AssetState::Loaded )
	{
		return nullptr;
	}
	return it->second.networks->networks.data();
}

uint64_t NetworkImpl::GetGeneration() const
{
	return m_generation;
}

void NetworkImpl::AcquireAsset( const std::string& assetPath )
{
	auto it = m_assets.find( assetPath );
	if( it != m_assets.end() )
	{
		++it->second.referenceCount;
		return;
	}
	auto& entry = m_assets[assetPath];
	entry.referenceCount = 1;
	auto embedded = m_embeddedAssets.find( assetPath );
	if( embedded != m_embeddedAssets.end() )
	{
		entry.embedded = true;
		// An embedded CAN file is not a CMF file
		entry.state = embedded->second.data ? AssetState::Loaded : AssetState::Failed;
		entry.data = embedded->second.data;
		return;
	}
	RequestFromLoader( assetPath, entry );
}

void NetworkImpl::AcquireNetwork( const std::string& networkPath )
{
	auto [it, added] = m_networks.try_emplace( networkPath );
	// The reference is counted before loading, so that a callback invoked during the request keeps the entry
	++it->second.referenceCount;
	if( added )
	{
		LoadNetwork( networkPath, it->second );
	}
	UpdateReferencedNetworks();
}

void NetworkImpl::ReleaseNetwork( const std::string& networkPath )
{
	auto it = m_networks.find( networkPath );
	if( it == m_networks.end() || it->second.referenceCount == 0 )
	{
		return;
	}
	--it->second.referenceCount;
	UpdateReferencedNetworks();
}

void NetworkImpl::LoadNetwork( const std::string& networkPath, NetworkEntry& entry )
{
	entry.error.clear();
	entry.networks = nullptr;
	entry.requestId = m_nextRequestId++;
	auto embedded = m_embeddedAssets.find( networkPath );
	if( embedded != m_embeddedAssets.end() )
	{
		entry.embedded = true;
		entry.networks = embedded->second.networks;
		entry.state = entry.networks ? AssetState::Loaded : AssetState::Failed;
		if( !entry.networks )
		{
			entry.error = "the embedded file is not a CAN file";
		}
		return;
	}
	entry.embedded = false;
	entry.state = AssetState::Pending;
	entry.requested = true;
	std::weak_ptr<bool> alive = m_aliveToken;
	const auto requestId = entry.requestId;
	// The callback may run before RequestLoadNetwork returns, so the entry must be fully set up at this point
	m_loader->RequestLoadNetwork( networkPath, [this, alive = std::move( alive ), requestId]( const can::Networks* networks ) {
		if( !alive.expired() )
		{
			OnNetworkLoaded( requestId, networks );
		}
	} );
}

void NetworkImpl::OnNetworkLoaded( uint32_t requestId, const can::Networks* networks )
{
	auto it = std::find_if( m_networks.begin(), m_networks.end(), [requestId]( const auto& network ) { return network.second.requestId == requestId; } );
	if( it == m_networks.end() || it->second.embedded )
	{
		// The request was released or superseded
		return;
	}
	// The loader validated the file
	auto& entry = it->second;
	entry.state = networks ? AssetState::Loaded : AssetState::Failed;
	entry.networks = networks;
	UpdateReferencedNetworks();
	MarkModified();
}

void NetworkImpl::UpdateReferencedNetworks()
{
	if( m_updatingNetworks )
	{
		return;
	}
	m_updatingNetworks = true;
	// The needed files are the ones referenced by nodes and, recursively, by the networks of loaded needed files.
	// Loading a new file may complete immediately and add dependencies, so the search repeats until nothing is added.
	std::set<std::string, std::less<>> needed;
	bool added = true;
	while( added )
	{
		added = false;
		needed.clear();
		std::vector<std::string> stack;
		for( const auto& [path, entry] : m_networks )
		{
			if( entry.referenceCount > 0 )
			{
				stack.push_back( path );
			}
		}
		while( !stack.empty() )
		{
			auto path = std::move( stack.back() );
			stack.pop_back();
			if( !needed.insert( path ).second )
			{
				continue;
			}
			auto it = m_networks.find( path );
			if( it == m_networks.end() )
			{
				auto& entry = m_networks[path];
				LoadNetwork( path, entry );
				added = true;
				continue;
			}
			if( it->second.state == AssetState::Loaded )
			{
				auto dependencies = GetNetworkDependencies( *it->second.networks );
				stack.insert( stack.end(), dependencies.begin(), dependencies.end() );
			}
		}
	}
	for( auto it = m_networks.begin(); it != m_networks.end(); )
	{
		if( needed.count( it->first ) != 0 )
		{
			++it;
			continue;
		}
		if( it->second.requested )
		{
			m_loader->ReleaseNetwork( it->first );
		}
		it = m_networks.erase( it );
	}
	m_updatingNetworks = false;
}

std::vector<std::string> NetworkImpl::FindReferenceCycle( const std::string& networkPath ) const
{
	// Depth-first search through the loaded files; the chain is the path from networkPath to the current file
	struct Frame
	{
		std::string path;
		std::vector<std::string> dependencies;
		size_t next = 0;
	};
	const auto getDependencies = [this]( const std::string& path ) {
		auto it = m_networks.find( path );
		return it != m_networks.end() && it->second.state == AssetState::Loaded ? GetNetworkDependencies( *it->second.networks ) : std::vector<std::string>();
	};
	if( networkPath == m_ownPath )
	{
		return { m_ownPath, networkPath };
	}
	std::set<std::string> done;
	std::vector<Frame> stack;
	stack.push_back( { networkPath, getDependencies( networkPath ), 0 } );
	while( !stack.empty() )
	{
		auto& frame = stack.back();
		if( frame.next == frame.dependencies.size() )
		{
			done.insert( frame.path );
			stack.pop_back();
			continue;
		}
		const auto dependency = frame.dependencies[frame.next++];
		const auto onStack = std::any_of( stack.begin(), stack.end(), [&dependency]( const Frame& other ) { return other.path == dependency; } );
		if( onStack || dependency == m_ownPath )
		{
			std::vector<std::string> chain;
			chain.reserve( stack.size() + 1 );
			for( const auto& other : stack )
			{
				chain.push_back( other.path );
			}
			chain.push_back( dependency );
			return chain;
		}
		if( done.count( dependency ) == 0 )
		{
			auto dependencies = getDependencies( dependency );
			stack.push_back( { dependency, std::move( dependencies ), 0 } );
		}
	}
	return {};
}

void NetworkImpl::ReleaseAsset( const std::string& assetPath )
{
	auto it = m_assets.find( assetPath );
	if( it == m_assets.end() || --it->second.referenceCount > 0 )
	{
		return;
	}
	if( !it->second.embedded )
	{
		ReleaseFromLoader( assetPath, it->second );
	}
	m_assets.erase( it );
}

void NetworkImpl::ReleaseFromLoader( const std::string& assetPath, const AssetEntry& entry )
{
	if( !detail::IsCamPath( assetPath ) )
	{
		m_loader->ReleaseCmf( assetPath );
		return;
	}
	// The CMF file was requested once the CAM file was loaded; its path is read before the CAM file is released
	if( entry.markers != nullptr )
	{
		m_loader->ReleaseCmf( ToStdStringView( entry.markers->cmfPath ) );
	}
	m_loader->ReleaseCam( assetPath );
}

void NetworkImpl::RequestFromLoader( const std::string& assetPath, AssetEntry& entry )
{
	entry.state = AssetState::Pending;
	entry.data = nullptr;
	entry.markers = nullptr;
	entry.requestId = m_nextRequestId++;
	const auto requestId = entry.requestId;
	if( !detail::IsCamPath( assetPath ) )
	{
		RequestCmf( assetPath, requestId );
		return;
	}
	std::weak_ptr<bool> alive = m_aliveToken;
	// The callback may run before RequestLoadCam returns, so the entry must be fully set up at this point
	m_loader->RequestLoadCam( assetPath, [this, alive = std::move( alive ), requestId]( const cam::MarkerFile* markers ) {
		if( !alive.expired() )
		{
			OnMarkersLoaded( requestId, markers );
		}
	} );
}

void NetworkImpl::RequestCmf( std::string_view path, uint32_t requestId )
{
	std::weak_ptr<bool> alive = m_aliveToken;
	// The callback may run before RequestLoadCmf returns
	m_loader->RequestLoadCmf( path, [this, alive = std::move( alive ), requestId]( const cmf::Data* data ) {
		if( !alive.expired() )
		{
			OnAssetLoaded( requestId, data );
		}
	} );
}

NetworkImpl::AssetEntry* NetworkImpl::FindRequest( uint32_t requestId )
{
	auto it = std::find_if( m_assets.begin(), m_assets.end(), [requestId]( const auto& asset ) { return asset.second.requestId == requestId; } );
	// Requests of released, superseded or embedded assets are ignored
	return it == m_assets.end() || it->second.embedded ? nullptr : &it->second;
}

void NetworkImpl::OnMarkersLoaded( uint32_t requestId, const cam::MarkerFile* markers )
{
	auto* entry = FindRequest( requestId );
	if( entry == nullptr )
	{
		return;
	}
	if( markers == nullptr )
	{
		entry->state = AssetState::Failed;
		MarkModified();
		return;
	}
	// The asset stays pending until the CMF file is loaded
	entry->markers = markers;
	RequestCmf( ToStdStringView( markers->cmfPath ), requestId );
}

void NetworkImpl::OnAssetLoaded( uint32_t requestId, const cmf::Data* data )
{
	auto* entry = FindRequest( requestId );
	if( entry == nullptr )
	{
		return;
	}
	entry->state = data ? AssetState::Loaded : AssetState::Failed;
	entry->data = data;
	MarkModified();
}

void NetworkImpl::ValidateNode( const GraphImpl& graph, AnimationNodeId id, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const
{
	const auto& node = *graph.GetNode( id );
	for( uint32_t socket = 0; socket < graph.GetInputCount( id ); ++socket )
	{
		const AnimationSocketRef input = { id, socket };
		if( graph.GetInputType( input ) == AnimationSocketType::Pose && !graph.GetConnection( input ) )
		{
			errors.push_back( prefix + "input '" + graph.GetInputName( input ) + "' is not connected" );
		}
	}

	const auto* skeleton = GetSkeleton();
	if( const auto* sample = std::get_if<AnimationSampleSettings>( &node.settings ) )
	{
		ValidateAnimationAsset( sample->assetPath, sample->animationName, prefix, warnings );
	}
	else if( const auto* blend = std::get_if<AnimationBlend1DSettings>( &node.settings ) )
	{
		ValidateBlend1D( *blend, prefix, errors, warnings );
	}
	else if( const auto* blend2D = std::get_if<AnimationBlend2DSettings>( &node.settings ) )
	{
		ValidateBlend2D( *blend2D, prefix, errors, warnings );
	}
	else if( const auto* additive = std::get_if<AnimationAdditiveBlend1DSettings>( &node.settings ) )
	{
		ValidateBlend1D( *additive, prefix, errors, warnings );
	}
	else if( const auto* additive2D = std::get_if<AnimationAdditiveBlend2DSettings>( &node.settings ) )
	{
		ValidateBlend2D( *additive2D, prefix, errors, warnings );
	}
	else if( const auto* mask = std::get_if<AnimationNamedBoneWeightsSettings>( &node.settings ) )
	{
		ValidateBoneMask( skeleton, *mask, prefix, warnings );
	}
	else if( const auto* weights = std::get_if<AnimationBoneWeightsSettings>( &node.settings ) )
	{
		ValidateBoneWeights( skeleton, *weights, prefix, warnings );
	}
	else if( const auto* parameter = std::get_if<AnimationParameterSettings>( &node.settings ) )
	{
		if( parameter->parameterIndex >= m_parameters.size() )
		{
			errors.push_back( prefix + "parameter index is out of range" );
		}
	}
	else if( const auto* expression = std::get_if<AnimationExpressionSettings>( &node.settings ) )
	{
		if( expression->expression.empty() )
		{
			errors.push_back( prefix + "no expression is set" );
		}
	}
	else if( const auto* random = std::get_if<AnimationRandomSwitchSettings>( &node.settings ) )
	{
		ValidateRandomWeights( *random, prefix, errors );
	}
	else if( const auto* stateMachine = std::get_if<AnimationStateMachineSettings>( &node.settings ) )
	{
		ValidateStateMachine( graph, id, *stateMachine, prefix, errors );
	}
	else if( const auto* reference = std::get_if<AnimationNetworkReferenceSettings>( &node.settings ) )
	{
		ValidateNetworkReference( graph, id, *reference, prefix, errors, warnings );
	}
	else if( const auto* runtime = std::get_if<AnimationRuntimeAnimationSettings>( &node.settings ); runtime && runtime->name.empty() )
	{
		errors.push_back( prefix + "no name is set" );
	}
}

void NetworkImpl::ValidateNetworkReference( const GraphImpl& graph, AnimationNodeId id, const AnimationNetworkReferenceSettings& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const
{
	const auto& path = settings.networkPath;
	if( path.empty() )
	{
		warnings.push_back( prefix + "no network is set" );
		return;
	}
	const auto& entry = m_networks.find( path )->second;
	if( entry.state == AssetState::Failed )
	{
		warnings.push_back( prefix + "failed to load network '" + path + "'" + ( entry.error.empty() ? std::string() : ": " + entry.error ) );
		return;
	}
	if( entry.state != AssetState::Loaded )
	{
		return;
	}
	const auto cycle = FindReferenceCycle( path );
	if( !cycle.empty() )
	{
		std::string chain;
		for( const auto& step : cycle )
		{
			chain += ( chain.empty() ? "'" : " -> '" ) + step + "'";
		}
		errors.push_back( prefix + "network references form a cycle: " + chain );
	}
	const auto& network = entry.networks->networks[0];
	// An embedded skeleton is only known by name
	const auto targetPath = network.skeletonAsset == can::NO_INDEX ? std::string_view() : ToStdStringView( network.assets[network.skeletonAsset].path );
	// A network without a skeleton only animates scalar curves, so it can be evaluated with any skeleton
	const bool hasSkeleton = network.skeletonAsset != can::NO_INDEX || !network.skeleton.empty();
	const bool sameSkeleton = !hasSkeleton || ( ToStdStringView( network.skeletonName ) == m_skeletonName && ( targetPath.empty() || m_skeletonPath.empty() || targetPath == m_skeletonPath ) );
	if( !sameSkeleton )
	{
		warnings.push_back( prefix + "network '" + path + "' uses a different skeleton" );
	}
	for( uint32_t socket = 0; socket < settings.inputs.size(); ++socket )
	{
		const auto& input = settings.inputs[socket];
		const bool used = input.overridden || graph.GetConnection( { id, socket } ).has_value();
		if( used && !HasParameter( network, input.name ) )
		{
			auto warning = prefix;
			warning.append( "input '" ).append( input.name ).append( "' doesn't match a parameter of network '" ).append( path ).append( "' and is ignored" );
			warnings.push_back( std::move( warning ) );
		}
	}
	if( graph.AreReferenceInputsOutOfDate( id ) )
	{
		warnings.push_back( prefix + "the inputs don't match the parameters of network '" + path + "'" );
	}
}

void NetworkImpl::ValidateStateMachine( const GraphImpl& graph, AnimationNodeId id, const AnimationStateMachineSettings& settings, const std::string& prefix, std::vector<std::string>& errors ) const
{
	if( settings.stateNames.empty() )
	{
		errors.push_back( prefix + "the state machine has no states" );
		return;
	}
	for( uint32_t state = 0; state < settings.stateNames.size(); ++state )
	{
		if( !graph.GetStateGraph( id, state )->GetOutputNode().IsSet() )
		{
			errors.push_back( prefix + GetStateLabel( settings, state ) + " has no Output node" );
		}
	}
	for( uint32_t i = 0; i < settings.transitions.size(); ++i )
	{
		const auto& transition = settings.transitions[i];
		if( transition.condition != AnimationTransitionCondition::Expression && transition.condition != AnimationTransitionCondition::Signal )
		{
			continue;
		}
		const auto transitionPrefix = prefix + "transition " + std::to_string( i ) + " (" + GetStateLabel( settings, transition.fromState ) + " to " + GetStateLabel( settings, transition.toState ) + "): ";
		const std::vector<std::string>* argumentNames = nullptr;
		if( transition.condition == AnimationTransitionCondition::Signal )
		{
			if( transition.signal >= m_signals.size() )
			{
				errors.push_back( transitionPrefix + "no signal is set" );
				continue;
			}
			argumentNames = &m_signals[transition.signal].argumentNames;
			// The guard is optional
			if( transition.expression.empty() )
			{
				continue;
			}
		}
		if( transition.expression.empty() )
		{
			errors.push_back( transitionPrefix + "no expression is set" );
			continue;
		}
		const auto result = ParseTransitionExpression( transition.expression, argumentNames );
		if( !result )
		{
			errors.push_back( transitionPrefix + result.error );
		}
	}
}

ValidationResult NetworkImpl::ParseTransitionExpression( const std::string& expression, const std::vector<std::string>* argumentNames ) const
{
	static const std::vector<std::string> noArguments;
	return ParseExpression( expression, detail::GetExpressionVariableNames( argumentNames ? *argumentNames : noArguments, GetParameterNames( m_parameters ), true ) );
}

void NetworkImpl::ValidateAnimationAsset( const std::string& assetPath, const std::string& animationName, const std::string& prefix, std::vector<std::string>& warnings ) const
{
	if( assetPath.empty() )
	{
		warnings.push_back( prefix + "no animation asset is set" );
		return;
	}
	const auto& entry = m_assets.find( assetPath )->second;
	if( entry.state == AssetState::Failed || ( entry.state == AssetState::Loaded && entry.data == nullptr ) )
	{
		const auto cmfNote = entry.markers ? " (CMF file '" + ToStdString( entry.markers->cmfPath ) + "')" : std::string();
		warnings.push_back( prefix + "failed to load animation asset '" + assetPath + "'" + cmfNote );
	}
	else if( entry.state == AssetState::Loaded && !GetAnimation( assetPath, animationName ) )
	{
		if( entry.markers )
		{
			warnings.push_back( prefix + "animation '" + animationName + "' of '" + assetPath + "' not found in '" + ToStdString( entry.markers->cmfPath ) + "'" );
		}
		else
		{
			warnings.push_back( prefix + "animation '" + animationName + "' not found in '" + assetPath + "'" );
		}
	}
}

template <typename Entry>
void NetworkImpl::ValidateBlendEntries( const std::vector<Entry>& entries, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const
{
	for( size_t i = 0; i < entries.size(); ++i )
	{
		const auto& entry = entries[i];
		const auto entryPrefix = prefix + "animation #" + std::to_string( i ) + ": ";
		ValidateAnimationAsset( entry.assetPath, entry.animationName, entryPrefix, warnings );
		if constexpr( std::is_same_v<Entry, AnimationAdditiveBlend1DEntry> || std::is_same_v<Entry, AnimationAdditiveBlend2DEntry> )
		{
			const auto* animation = entry.assetPath.empty() ? nullptr : GetAnimation( entry.assetPath, entry.animationName );
			detail::ValidateAdditiveBase( entry.basePose, entry.baseTime, animation, entryPrefix, errors, warnings );
		}
	}
}

template <typename Entry>
void NetworkImpl::ValidateBlend1D( const AnimationBlend1DSettingsOf<Entry>& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const
{
	detail::Blend1DValues values;
	values.minX = settings.minX;
	values.maxX = settings.maxX;
	values.smoothingTime = settings.smoothingTime;
	values.extrapolateSpeed = settings.extrapolateSpeed;
	for( const auto& entry : settings.entries )
	{
		values.positions.push_back( entry.x );
	}
	ValidateBlendEntries( settings.entries, prefix, errors, warnings );
	detail::ValidateBlend1DSettings( values, prefix, errors, warnings );
}

template <typename Entry>
void NetworkImpl::ValidateBlend2D( const AnimationBlend2DSettingsOf<Entry>& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const
{
	detail::Blend2DValues values;
	values.minX = settings.minX;
	values.maxX = settings.maxX;
	values.minY = settings.minY;
	values.maxY = settings.maxY;
	values.smoothingTimeX = settings.smoothingTimeX;
	values.smoothingTimeY = settings.smoothingTimeY;
	values.extrapolateSpeed = settings.extrapolateSpeed;
	for( const auto& entry : settings.entries )
	{
		values.positions.push_back( { entry.x, entry.y } );
	}
	ValidateBlendEntries( settings.entries, prefix, errors, warnings );
	detail::ValidateBlend2DSettings( values, prefix, errors, warnings );
}

bool NetworkImpl::IsParameterReferenced( uint32_t index ) const
{
	bool referenced = false;
	ForEachGraph( *m_rootGraph, [index, &referenced]( const GraphImpl& graph ) {
		for( const auto id : graph.GetNodes() )
		{
			const auto* parameter = graph.GetSettings<AnimationParameterSettings>( id );
			referenced = referenced || ( parameter && parameter->parameterIndex == index );
		}
	} );
	return referenced;
}

void NetworkImpl::ShiftParameterReferences( uint32_t removedIndex )
{
	ForEachGraph( *m_rootGraph, [removedIndex]( GraphImpl& graph ) {
		for( auto& slot : graph.m_slots )
		{
			auto* parameter = std::get_if<AnimationParameterSettings>( &slot.node.settings );
			if( slot.alive && parameter && parameter->parameterIndex > removedIndex )
			{
				--parameter->parameterIndex;
			}
		}
	} );
	for( auto& signal : m_signals )
	{
		for( auto& action : signal.actions )
		{
			if( action.parameterIndex == removedIndex )
			{
				action.parameterIndex = can::NO_INDEX;
			}
			else if( action.parameterIndex != can::NO_INDEX && action.parameterIndex > removedIndex )
			{
				--action.parameterIndex;
			}
		}
	}
}

void NetworkImpl::ShiftSignalReferences( uint32_t removedIndex )
{
	ForEachGraph( *m_rootGraph, [removedIndex]( GraphImpl& graph ) {
		for( auto& slot : graph.m_slots )
		{
			auto* settings = std::get_if<AnimationStateMachineSettings>( &slot.node.settings );
			if( !slot.alive || !settings )
			{
				continue;
			}
			for( auto& transition : settings->transitions )
			{
				if( transition.signal == removedIndex )
				{
					transition.signal = can::NO_INDEX;
				}
				else if( transition.signal != can::NO_INDEX && transition.signal > removedIndex )
				{
					--transition.signal;
				}
			}
		}
	} );
}

void NetworkImpl::MarkModified()
{
	++m_generation;
}

// Serialization

class NetworkImpl::Serializer
{
public:
	static ValidationResult Save( const NetworkImpl& builder, std::vector<uint8_t>& file )
	{
		Serializer serializer( builder );
		return serializer.Write( file );
	}

	/** A graph in save order with the indices assigned to its subgraphs and state graphs. */
	struct OrderedGraph
	{
		const GraphImpl* graph = nullptr;
		/** Graph index of the subgraph of each slot, NO_INDEX for slots without a live subgraph. */
		std::vector<uint32_t> subgraphIndices;
		/** Graph indices of the state graphs of each slot, empty for slots that are not live StateMachine nodes. */
		std::vector<std::vector<uint32_t>> stateIndices;
	};

	// Returns true if a slot holds a node to include: a live node that is used, or any live node if used is nullptr
	static bool IsIncluded( const GraphImpl& graph, uint32_t slotIndex, const UsedNodes* used )
	{
		const auto& slot = graph.m_slots[slotIndex];
		return slot.alive && ( used == nullptr || used->IsUsed( graph, { slotIndex, slot.generation } ) );
	}

	// Numbers the graphs in the order they are saved: the root graph is 0, and the subgraphs and state graphs of a
	// graph get the next free indices in slot order (states in state order) when the graph is visited. Graphs are
	// visited depth first, last contained graph first. With used set, only the graphs of used nodes are numbered.
	static std::vector<OrderedGraph> OrderGraphs( const GraphImpl& root, const UsedNodes* used )
	{
		std::vector<OrderedGraph> graphs( 1 );
		graphs[0].graph = &root;
		std::vector<uint32_t> pending = { 0 };
		while( !pending.empty() )
		{
			const auto graphIndex = pending.back();
			pending.pop_back();
			const auto& graph = *graphs[graphIndex].graph;
			const auto& slots = graph.m_slots;
			std::vector<uint32_t> subgraphIndices( slots.size(), can::NO_INDEX );
			std::vector<std::vector<uint32_t>> stateIndices( slots.size() );
			for( uint32_t i = 0; i < slots.size(); ++i )
			{
				if( !IsIncluded( graph, i, used ) )
				{
					continue;
				}
				if( slots[i].subgraph )
				{
					subgraphIndices[i] = static_cast<uint32_t>( graphs.size() );
					pending.push_back( subgraphIndices[i] );
					graphs.push_back( { slots[i].subgraph.get(), {}, {} } );
				}
				for( const auto& state : slots[i].states )
				{
					stateIndices[i].push_back( static_cast<uint32_t>( graphs.size() ) );
					pending.push_back( stateIndices[i].back() );
					graphs.push_back( { state.get(), {}, {} } );
				}
			}
			graphs[graphIndex].subgraphIndices = std::move( subgraphIndices );
			graphs[graphIndex].stateIndices = std::move( stateIndices );
		}
		return graphs;
	}

	// Returns the graphs and nodes of OrderGraphs with the same used argument
	static std::vector<AnimationGraphLayout> GetLayout( const GraphImpl& root, const UsedNodes* used )
	{
		std::vector<AnimationGraphLayout> layout;
		for( const auto& ordered : OrderGraphs( root, used ) )
		{
			const auto& graph = *ordered.graph;
			std::vector<AnimationNodeId> nodes;
			for( uint32_t i = 0; i < graph.m_slots.size(); ++i )
			{
				if( IsIncluded( graph, i, used ) )
				{
					nodes.push_back( { i, graph.m_slots[i].generation } );
				}
			}
			layout.push_back( { &graph.GetFacade(), std::move( nodes ) } );
		}
		return layout;
	}

private:
	const NetworkImpl* m_builder = nullptr;
	/** Nodes to save. */
	UsedNodes m_used;
	MemoryAllocator m_allocator;
	can::NetworkData m_data;
	std::map<std::string, uint32_t, std::less<>> m_assetIndices;
	/** Embedded animations to store. */
	std::vector<cmf::Animation> m_animations;
	/** Index in m_animations of each stored animation, keyed by the animation in its embedded asset. */
	std::map<const cmf::Animation*, uint32_t> m_animationIndices;
	std::vector<can::Graph> m_graphs;
	/** Embedded networks; m_networks[i] is stored at index i + 1 of Networks::networks. */
	std::vector<can::NetworkData> m_networks;
	/** Index in Networks::networks of the root network of each embedded CAN file. */
	std::map<std::string, uint32_t, std::less<>> m_networkIndices;
	/** Embedded CAN files being copied, to detect reference cycles. */
	std::set<std::string, std::less<>> m_copyingNetworks;
	/** First problem found while writing. */
	std::string m_error;

	explicit Serializer( const NetworkImpl& builder ) :
		m_builder( &builder ),
		m_used( *builder.m_rootGraph )
	{
	}

	ValidationResult Write( std::vector<uint8_t>& file )
	{
		WriteSkeleton();
		for( const auto& parameter : m_builder->m_parameters )
		{
			Modify( m_data.parameters, m_allocator ).push_back( { m_allocator.AllocateString( parameter.name ), parameter.defaultValue, parameter.minValue, parameter.maxValue } );
		}
		WriteGraphs( *m_builder->m_rootGraph );
		WriteSignals();
		if( !m_error.empty() )
		{
			return { false, m_error };
		}
		Modify( m_data.graphs, m_allocator ) = m_graphs;
		Modify( m_data.animations, m_allocator ) = m_animations;
		file = WriteFile();
		return { true, {} };
	}

	void SetMissingError( const std::string& kind, const std::string& path, const std::string& name )
	{
		if( m_error.empty() )
		{
			m_error = "The embedded asset '" + path + "' has no " + kind + ( name.empty() ? std::string() : " named '" + name + "'" );
		}
	}

	// Stores the skeleton itself if it comes from an embedded asset, otherwise a reference to its external asset
	void WriteSkeleton()
	{
		const auto& path = m_builder->m_skeletonPath;
		const auto& name = m_builder->m_skeletonName;
		m_data.skeletonName = m_allocator.AllocateString( name );
		if( path.empty() )
		{
			// A network without a skeleton
			return;
		}
		const auto embedded = m_builder->m_embeddedAssets.find( path );
		if( embedded == m_builder->m_embeddedAssets.end() )
		{
			m_data.skeletonAsset = GetAssetIndex( path );
			return;
		}
		const auto* skeleton = embedded->second.data ? detail::FindSkeleton( *embedded->second.data, name ) : nullptr;
		if( skeleton == nullptr )
		{
			SetMissingError( "skeleton", path, name );
			return;
		}
		Modify( m_data.skeleton, m_allocator ).push_back( *skeleton );
	}

	// Returns the index in m_animations of an animation of an embedded asset, adding it on first use
	uint32_t GetEmbeddedAnimationIndex( const std::string& path, const EmbeddedAsset& asset, const std::string& name )
	{
		const auto* animation = asset.data ? detail::FindAnimation( *asset.data, name ) : nullptr;
		if( animation == nullptr )
		{
			SetMissingError( "animation", path, name );
			return can::NO_INDEX;
		}
		const auto [it, added] = m_animationIndices.emplace( animation, static_cast<uint32_t>( m_animations.size() ) );
		if( added )
		{
			m_animations.push_back( *animation );
		}
		return it->second;
	}

	uint32_t GetAssetIndex( const std::string& path )
	{
		if( path.empty() )
		{
			return can::NO_INDEX;
		}
		auto it = m_assetIndices.find( path );
		if( it != m_assetIndices.end() )
		{
			return it->second;
		}
		const auto index = static_cast<uint32_t>( m_data.assets.size() );
		Modify( m_data.assets, m_allocator ).push_back( { m_allocator.AllocateString( path ) } );
		m_assetIndices.emplace( path, index );
		return index;
	}

	// Writes the root graph and the subgraphs and state graphs of used nodes to m_graphs
	void WriteGraphs( const GraphImpl& root )
	{
		const auto graphs = OrderGraphs( root, &m_used );
		m_graphs.resize( graphs.size() );
		// Graphs are written in the order they were numbered, which determines the order of the asset table
		std::vector<uint32_t> pending = { 0 };
		while( !pending.empty() )
		{
			const auto graphIndex = pending.back();
			pending.pop_back();
			const auto& ordered = graphs[graphIndex];
			WriteGraph( *ordered.graph, graphIndex, ordered );
			for( uint32_t i = 0; i < ordered.subgraphIndices.size(); ++i )
			{
				if( ordered.subgraphIndices[i] != can::NO_INDEX )
				{
					pending.push_back( ordered.subgraphIndices[i] );
				}
				pending.insert( pending.end(), ordered.stateIndices[i].begin(), ordered.stateIndices[i].end() );
			}
		}
	}

	// Writes a graph to m_graphs[graphIndex]
	void WriteGraph( const GraphImpl& graph, uint32_t graphIndex, const OrderedGraph& ordered )
	{
		const auto& subgraphIndices = ordered.subgraphIndices;
		// Nodes are stored without the slots of removed and unused nodes
		can::Graph result;
		std::vector<uint32_t> nodeIndices( graph.m_slots.size(), can::NO_INDEX );
		std::vector<can::Node> nodes;
		for( uint32_t i = 0; i < graph.m_slots.size(); ++i )
		{
			const auto& slot = graph.m_slots[i];
			if( !IsIncluded( graph, i, &m_used ) )
			{
				continue;
			}
			nodeIndices[i] = static_cast<uint32_t>( nodes.size() );
			nodes.push_back( WriteNode( slot.node, result ) );
			if( slot.subgraph )
			{
				nodes.back().dataIndex = AddNodeData( result.subgraphNodes, can::SubgraphNode{ subgraphIndices[i] } );
			}
			if( const auto* stateMachine = std::get_if<AnimationStateMachineSettings>( &slot.node.settings ) )
			{
				nodes.back().dataIndex = AddNodeData( result.stateMachineNodes, WriteStateMachine( *stateMachine, ordered.stateIndices[i] ) );
			}
		}

		std::vector<can::Edge> edges;
		edges.reserve( graph.m_edges.size() );
		for( const auto& edge : graph.m_edges )
		{
			// The source of an edge to a used node is used; edges from used nodes to unused nodes are left out
			const auto from = nodeIndices[edge.from.node.index];
			const auto to = nodeIndices[edge.to.node.index];
			if( from != can::NO_INDEX && to != can::NO_INDEX )
			{
				edges.push_back( { { from, edge.from.socket }, { to, edge.to.socket } } );
			}
		}

		Modify( result.nodes, m_allocator ) = nodes;
		Modify( result.edges, m_allocator ) = edges;
		for( const auto& id : graph.m_interfaceInputs )
		{
			Modify( result.interfaceInputs, m_allocator ).push_back( nodeIndices[id.index] );
		}
		for( const auto& id : graph.m_interfaceOutputs )
		{
			Modify( result.interfaceOutputs, m_allocator ).push_back( nodeIndices[id.index] );
		}
		m_graphs[graphIndex] = result;
	}

	// Appends node data to a graph table and returns its index
	template <typename T>
	uint32_t AddNodeData( Span<T>& table, const T& data )
	{
		Modify( table, m_allocator ).push_back( data );
		return static_cast<uint32_t>( table.size() - 1 );
	}

	Span<String> WriteStrings( const std::vector<std::string>& strings )
	{
		auto result = m_allocator.AllocateSpan<String>( strings.size() );
		for( size_t i = 0; i < strings.size(); ++i )
		{
			result[i] = m_allocator.AllocateString( strings[i] );
		}
		return result;
	}

	// Writes the common node data and adds the type specific data to the graph tables
	can::Node WriteNode( const AnimationNode& node, can::Graph& graph )
	{
		can::Node result;
		result.type = node.type;
		result.name = m_allocator.AllocateString( node.name );
		Modify( result.inputConstants, m_allocator ) = node.inputConstants;
		std::visit( [this, &result, &graph]( const auto& settings ) { result.dataIndex = this->WriteSettings( settings, graph ); }, node.settings );
		return result;
	}

	static uint32_t WriteSettings( const std::monostate& /*settings*/, can::Graph& /*graph*/ )
	{
		return can::NO_INDEX;
	}

	uint32_t WriteSettings( const AnimationInterfaceSettings& settings, can::Graph& graph )
	{
		can::InterfaceNode data;
		data.type = settings.type;
		data.name = m_allocator.AllocateString( settings.name );
		return AddNodeData( graph.interfaceNodes, data );
	}

	uint32_t WriteSettings( const AnimationParameterSettings& settings, can::Graph& graph )
	{
		return AddNodeData( graph.parameterNodes, can::ParameterNode{ settings.parameterIndex } );
	}

	uint32_t WriteSettings( const AnimationSampleSettings& settings, can::Graph& graph )
	{
		can::AnimationSampleNode data;
		data.animationName = m_allocator.AllocateString( settings.animationName );
		data.syncGroup = m_allocator.AllocateString( settings.syncGroup );
		data.syncRole = settings.syncRole;
		const auto embedded = m_builder->m_embeddedAssets.find( settings.assetPath );
		if( embedded == m_builder->m_embeddedAssets.end() )
		{
			data.assetIndex = GetAssetIndex( settings.assetPath );
		}
		else
		{
			data.embeddedAnimation = GetEmbeddedAnimationIndex( embedded->first, embedded->second, settings.animationName );
		}
		return AddNodeData( graph.animationSampleNodes, data );
	}

	// Writes the animation reference of an entry of a blend space node
	template <typename Target, typename Entry>
	void WriteBlendEntry( Target& target, const Entry& entry )
	{
		// The allocated memory is zeroed, which is not the default of the indices
		target = {};
		target.x = entry.x;
		if constexpr( std::is_same_v<Entry, AnimationBlend2DEntry> || std::is_same_v<Entry, AnimationAdditiveBlend2DEntry> )
		{
			target.y = entry.y;
		}
		if constexpr( std::is_same_v<Entry, AnimationAdditiveBlend1DEntry> || std::is_same_v<Entry, AnimationAdditiveBlend2DEntry> )
		{
			target.basePose = entry.basePose;
			target.baseTime = entry.baseTime;
		}
		target.animationName = m_allocator.AllocateString( entry.animationName );
		const auto embedded = m_builder->m_embeddedAssets.find( entry.assetPath );
		if( embedded == m_builder->m_embeddedAssets.end() )
		{
			target.assetIndex = GetAssetIndex( entry.assetPath );
		}
		else
		{
			target.embeddedAnimation = GetEmbeddedAnimationIndex( embedded->first, embedded->second, entry.animationName );
		}
	}

	uint32_t WriteSettings( const AnimationBlend1DSettings& settings, can::Graph& graph )
	{
		return AddNodeData( graph.blend1DNodes, WriteBlend1D<can::Blend1DNode, can::Blend1DEntry>( settings ) );
	}

	uint32_t WriteSettings( const AnimationAdditiveBlendSettings& settings, can::Graph& graph )
	{
		can::AdditiveBlendNode data;
		data.additiveSpace = settings.additiveSpace;
		return AddNodeData( graph.additiveBlendNodes, data );
	}

	uint32_t WriteSettings( const AnimationAdditiveBlend1DSettings& settings, can::Graph& graph )
	{
		auto data = WriteBlend1D<can::AdditiveBlend1DNode, can::AdditiveBlend1DEntry>( settings );
		data.additiveSpace = settings.additiveSpace;
		return AddNodeData( graph.additiveBlend1DNodes, data );
	}

	uint32_t WriteSettings( const AnimationBlend2DSettings& settings, can::Graph& graph )
	{
		return AddNodeData( graph.blend2DNodes, WriteBlend2D<can::Blend2DNode, can::Blend2DEntry>( settings ) );
	}

	uint32_t WriteSettings( const AnimationAdditiveBlend2DSettings& settings, can::Graph& graph )
	{
		auto data = WriteBlend2D<can::AdditiveBlend2DNode, can::AdditiveBlend2DEntry>( settings );
		data.additiveSpace = settings.additiveSpace;
		return AddNodeData( graph.additiveBlend2DNodes, data );
	}

	template <typename Node, typename TargetEntry, typename Entry>
	Node WriteBlend1D( const AnimationBlend1DSettingsOf<Entry>& settings )
	{
		Node data;
		data.minX = settings.minX;
		data.maxX = settings.maxX;
		data.smoothing = settings.smoothing;
		data.smoothingTime = settings.smoothingTime;
		data.flags = ( settings.synchronized ? can::BLEND_1D_SYNCHRONIZED : 0 ) | ( settings.extrapolateSpeed ? can::BLEND_1D_EXTRAPOLATE_SPEED : 0 );
		data.inputName = m_allocator.AllocateString( settings.inputName );
		auto entries = settings.entries;
		std::stable_sort( entries.begin(), entries.end(), []( const Entry& a, const Entry& b ) { return a.x < b.x; } );
		data.entries = m_allocator.AllocateSpan<TargetEntry>( entries.size() );
		for( size_t i = 0; i < entries.size(); ++i )
		{
			WriteBlendEntry( data.entries[i], entries[i] );
		}
		return data;
	}

	template <typename Node, typename TargetEntry, typename Entry>
	Node WriteBlend2D( const AnimationBlend2DSettingsOf<Entry>& settings )
	{
		Node data;
		data.minX = settings.minX;
		data.maxX = settings.maxX;
		data.minY = settings.minY;
		data.maxY = settings.maxY;
		data.smoothingX = settings.smoothingX;
		data.smoothingY = settings.smoothingY;
		data.smoothingTimeX = settings.smoothingTimeX;
		data.smoothingTimeY = settings.smoothingTimeY;
		data.mode = settings.mode;
		data.flags = ( settings.synchronized ? can::BLEND_2D_SYNCHRONIZED : 0 ) | ( settings.extrapolateSpeed ? can::BLEND_2D_EXTRAPOLATE_SPEED : 0 );
		data.inputNameX = m_allocator.AllocateString( settings.inputNameX );
		data.inputNameY = m_allocator.AllocateString( settings.inputNameY );
		data.entries = m_allocator.AllocateSpan<TargetEntry>( settings.entries.size() );
		for( size_t i = 0; i < settings.entries.size(); ++i )
		{
			WriteBlendEntry( data.entries[i], settings.entries[i] );
		}
		return data;
	}

	uint32_t WriteSettings( const AnimationSwitchSettings& settings, can::Graph& graph )
	{
		return AddNodeData( graph.switchNodes, can::SwitchNode{ settings.poseInputCount } );
	}

	uint32_t WriteSettings( const AnimationRandomSwitchSettings& settings, can::Graph& graph )
	{
		can::RandomSwitchNode data;
		data.poseInputCount = settings.poseInputCount;
		data.flags = settings.rerollOnActivate ? can::RANDOM_SWITCH_REROLL_ON_ACTIVATE : 0;
		Modify( data.weights, m_allocator ) = settings.weights;
		return AddNodeData( graph.randomSwitchNodes, data );
	}

	uint32_t WriteSettings( const AnimationNamedBoneWeightsSettings& settings, can::Graph& graph )
	{
		can::NamedBoneWeightsNode data;
		data.maskName = m_allocator.AllocateString( settings.maskName );
		data.curveWeight = settings.curveWeight;
		return AddNodeData( graph.namedBoneWeightsNodes, data );
	}

	uint32_t WriteSettings( const AnimationRuntimeAnimationSettings& settings, can::Graph& graph )
	{
		can::RuntimeAnimationNode data;
		data.name = m_allocator.AllocateString( settings.name );
		return AddNodeData( graph.runtimeAnimationNodes, data );
	}

	uint32_t WriteSettings( const AnimationBoneWeightsSettings& settings, can::Graph& graph )
	{
		can::BoneWeightsNode data;
		data.defaultWeight = settings.defaultWeight;
		data.curveDefaultWeight = settings.curveDefaultWeight;
		data.weights = WriteNamedWeights( settings.weights );
		data.curveWeights = WriteNamedWeights( settings.curveWeights );
		return AddNodeData( graph.boneWeightsNodes, data );
	}

	Span<can::NamedBoneWeight> WriteNamedWeights( const std::vector<AnimationNamedBoneWeight>& weights )
	{
		auto result = m_allocator.AllocateSpan<can::NamedBoneWeight>( weights.size() );
		for( size_t i = 0; i < weights.size(); ++i )
		{
			result[i].bone = m_allocator.AllocateString( weights[i].bone );
			result[i].weight = weights[i].weight;
		}
		return result;
	}

	uint32_t WriteSettings( const AnimationExpressionSettings& settings, can::Graph& graph )
	{
		can::ExpressionNode data;
		data.expression = m_allocator.AllocateString( settings.expression );
		data.inputNames = WriteStrings( settings.inputNames );
		return AddNodeData( graph.expressionNodes, data );
	}

	uint32_t WriteSettings( const AnimationNetworkReferenceSettings& settings, can::Graph& graph )
	{
		can::NetworkReferenceNode data;
		data.inputs = m_allocator.AllocateSpan<can::ReferenceInput>( settings.inputs.size() );
		for( size_t i = 0; i < settings.inputs.size(); ++i )
		{
			data.inputs[i].name = m_allocator.AllocateString( settings.inputs[i].name );
			data.inputs[i].flags = settings.inputs[i].overridden ? can::REFERENCE_INPUT_OVERRIDDEN : 0;
		}
		if( IsEmbeddedNetwork( settings.networkPath ) )
		{
			data.embeddedNetwork = GetEmbeddedNetworkIndex( settings.networkPath );
		}
		else
		{
			data.assetIndex = GetAssetIndex( settings.networkPath );
		}
		return AddNodeData( graph.networkReferenceNodes, data );
	}

	[[nodiscard]] bool IsEmbeddedNetwork( std::string_view path ) const
	{
		const auto embedded = m_builder->m_embeddedAssets.find( path );
		return embedded != m_builder->m_embeddedAssets.end() && embedded->second.networks != nullptr;
	}

	// Returns the index in Networks::networks of the root network of an embedded CAN file, copying its networks on
	// first use. Files with the same contents are stored once.
	uint32_t GetEmbeddedNetworkIndex( const std::string& path ) // NOLINT(misc-no-recursion): embedded files that are being copied end the recursion
	{
		if( m_copyingNetworks.count( path ) != 0 )
		{
			if( m_error.empty() )
			{
				m_error = "Embedded network references form a cycle through '" + path + "'";
			}
			return can::NO_INDEX;
		}
		const auto existing = m_networkIndices.find( path );
		if( existing != m_networkIndices.end() )
		{
			return existing->second;
		}
		const auto& asset = m_builder->m_embeddedAssets.find( path )->second;
		for( const auto& [otherPath, index] : m_networkIndices )
		{
			if( m_builder->m_embeddedAssets.find( otherPath )->second.file == asset.file )
			{
				m_networkIndices.emplace( path, index );
				return index;
			}
		}
		const auto& networks = asset.networks->networks;
		const auto base = static_cast<uint32_t>( m_networks.size() + 1 );
		m_networks.resize( m_networks.size() + networks.size() );
		m_networkIndices.emplace( path, base );
		m_copyingNetworks.insert( path );
		for( uint32_t i = 0; i < networks.size(); ++i )
		{
			// Copying may embed further files, which appends to m_networks
			auto copy = CopyEmbeddedNetwork( networks[i], base );
			m_networks[base - 1 + i] = copy;
		}
		m_copyingNetworks.erase( path );
		return base;
	}

	// Copies a network of an embedded CAN file whose first network is stored at index base. References to the other
	// networks of the file are shifted by base, and references to embedded CAN files become embedded references.
	can::NetworkData CopyEmbeddedNetwork( const can::NetworkData& source, uint32_t base ) // NOLINT(misc-no-recursion): see GetEmbeddedNetworkIndex
	{
		auto result = source;
		// Embedded networks are played with the skeleton of the root network; skeletonName is kept for diagnostics
		result.skeleton = {};
		std::vector<can::Graph> graphs( source.graphs.begin(), source.graphs.end() );
		for( auto& graph : graphs )
		{
			if( graph.networkReferenceNodes.empty() )
			{
				continue;
			}
			std::vector<can::NetworkReferenceNode> references( graph.networkReferenceNodes.begin(), graph.networkReferenceNodes.end() );
			for( auto& reference : references )
			{
				if( reference.embeddedNetwork != can::NO_INDEX )
				{
					reference.embeddedNetwork += base;
					continue;
				}
				if( reference.assetIndex == can::NO_INDEX )
				{
					continue;
				}
				const auto path = ToStdString( source.assets[reference.assetIndex].path );
				if( IsEmbeddedNetwork( path ) )
				{
					// The asset entry stays in the table unused; networks only load the assets their nodes use
					reference.embeddedNetwork = GetEmbeddedNetworkIndex( path );
					reference.assetIndex = can::NO_INDEX;
				}
			}
			Modify( graph.networkReferenceNodes, m_allocator ) = references;
		}
		Modify( result.graphs, m_allocator ) = graphs;
		return result;
	}

	// StateMachine data needs the indices of the state graphs, so WriteGraph adds it (see WriteStateMachine)
	static uint32_t WriteSettings( const AnimationStateMachineSettings& /*settings*/, can::Graph& /*graph*/ )
	{
		return can::NO_INDEX;
	}

	can::StateMachineNode WriteStateMachine( const AnimationStateMachineSettings& settings, const std::vector<uint32_t>& stateGraphIndices )
	{
		can::StateMachineNode data;
		data.startState = settings.startState;
		data.flags = settings.resumeOnActivate ? can::STATE_MACHINE_RESUME_ON_ACTIVATE : 0;
		data.states = m_allocator.AllocateSpan<can::StateMachineState>( settings.stateNames.size() );
		for( size_t i = 0; i < settings.stateNames.size(); ++i )
		{
			data.states[i].graphIndex = stateGraphIndices[i];
			data.states[i].name = m_allocator.AllocateString( settings.stateNames[i] );
		}
		data.transitions = m_allocator.AllocateSpan<can::StateMachineTransition>( settings.transitions.size() );
		for( size_t i = 0; i < settings.transitions.size(); ++i )
		{
			const auto& transition = settings.transitions[i];
			auto& target = data.transitions[i];
			target.fromState = transition.fromState;
			target.toState = transition.toState;
			target.condition = transition.condition;
			target.duration = transition.duration;
			target.timeout = transition.timeout;
			target.expression = m_allocator.AllocateString( transition.expression );
			if( transition.condition == AnimationTransitionCondition::Signal )
			{
				if( transition.signal >= m_builder->m_signals.size() && m_error.empty() )
				{
					m_error = "A transition has a Signal condition without a signal";
				}
				target.signalIndex = transition.signal;
			}
		}
		return data;
	}

	void WriteSignals()
	{
		const auto& signals = m_builder->m_signals;
		m_data.signals = m_allocator.AllocateSpan<can::Signal>( signals.size() );
		for( size_t i = 0; i < signals.size(); ++i )
		{
			const auto& signal = signals[i];
			auto& target = m_data.signals[i];
			target.name = m_allocator.AllocateString( signal.name );
			target.argumentNames = m_allocator.AllocateSpan<cmf::String>( signal.argumentNames.size() );
			for( size_t a = 0; a < signal.argumentNames.size(); ++a )
			{
				target.argumentNames[a] = m_allocator.AllocateString( signal.argumentNames[a] );
			}
			target.actions = m_allocator.AllocateSpan<can::SignalAction>( signal.actions.size() );
			for( size_t a = 0; a < signal.actions.size(); ++a )
			{
				const auto& action = signal.actions[a];
				if( action.parameterIndex >= m_builder->m_parameters.size() && m_error.empty() )
				{
					m_error = "Signal '" + signal.name + "' has an action without a parameter";
				}
				target.actions[a].type = action.type;
				target.actions[a].parameterIndex = action.parameterIndex;
				target.actions[a].expression = m_allocator.AllocateString( action.expression );
			}
		}
	}

	cmf::Metadata WriteMetadata()
	{
		cmf::Metadata metadata;
		metadata.entries = m_allocator.AllocateSpan<cmf::MetadataEntry>( m_builder->m_metadata.size() );
		auto* entry = metadata.entries.begin();
		for( const auto& [key, value] : m_builder->m_metadata )
		{
			entry->key = m_allocator.AllocateString( key );
			entry->value = m_allocator.AllocateString( value );
			++entry;
		}
		return metadata;
	}

	static uint32_t Align( uint32_t offset )
	{
		constexpr uint32_t alignment = 8;
		return ( offset + alignment - 1 ) / alignment * alignment;
	}

	std::vector<uint8_t> WriteFile()
	{
		std::vector<can::NetworkData> allNetworks = { m_data };
		allNetworks.insert( allNetworks.end(), m_networks.begin(), m_networks.end() );
		can::Networks networks;
		Modify( networks.networks, m_allocator ) = allNetworks;
		auto network = Flatten( networks );
		PointersToOffsets( *reinterpret_cast<can::Networks*>( network.data.get() ) ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): Flatten returns the flattened root structure

		FlattenedBuffer metadata;
		if( !m_builder->m_metadata.empty() )
		{
			metadata = Flatten( WriteMetadata() );
			PointersToOffsets( *reinterpret_cast<cmf::Metadata*>( metadata.data.get() ) ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): Flatten returns the flattened root structure
		}

		can::Header header;
		Modify( header.sections, m_allocator ).push_back( { 0, static_cast<uint32_t>( network.size ), can::SectionType::Network } );
		if( metadata.data )
		{
			Modify( header.sections, m_allocator ).push_back( { 0, static_cast<uint32_t>( metadata.size ), can::SectionType::Metadata } );
		}
		auto flattenedHeader = Flatten( header );
		auto& fileHeader = *reinterpret_cast<can::Header*>( flattenedHeader.data.get() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): Flatten returns the flattened root structure
		fileHeader.headerSize = static_cast<uint32_t>( flattenedHeader.size );
		uint32_t offset = fileHeader.headerSize;
		for( auto& section : fileHeader.sections )
		{
			section.offset = Align( offset );
			offset = section.offset + section.size;
		}
		std::vector<uint8_t> result( offset, 0 );
		const auto& sections = fileHeader.sections;
		std::memcpy( result.data() + sections[0].offset, network.data.get(), network.size );
		if( metadata.data )
		{
			std::memcpy( result.data() + sections[1].offset, metadata.data.get(), metadata.size );
		}
		PointersToOffsets( fileHeader );
		std::memcpy( result.data(), flattenedHeader.data.get(), flattenedHeader.size );

		constexpr size_t crcEnd = offsetof( can::Header, crc32 ) + sizeof( can::Header::crc32 );
		const auto crc = ComputeCrc32( result.data() + crcEnd, result.size() - crcEnd );
		std::memcpy( result.data() + offsetof( can::Header, crc32 ), &crc, sizeof( crc ) );
		return result;
	}
};

ValidationResult NetworkImpl::Save( std::vector<uint8_t>& file ) const
{
	return Serializer::Save( *this, file );
}

std::vector<AnimationGraphLayout> NetworkImpl::GetSaveLayout() const
{
	const UsedNodes used( *m_rootGraph );
	return Serializer::GetLayout( *m_rootGraph, &used );
}

std::vector<AnimationGraphLayout> NetworkImpl::GetLayout() const
{
	return Serializer::GetLayout( *m_rootGraph, nullptr );
}

void NetworkImpl::Clear()
{
	m_rootGraph->ReleaseAssets();
	if( !m_skeletonPath.empty() )
	{
		ReleaseAsset( m_skeletonPath );
	}
	m_skeletonPath.clear();
	m_skeletonName.clear();
	m_rootGraph = std::unique_ptr<GraphImpl>( new GraphImpl( *this, nullptr, {}, false ) );
	m_parameters.clear();
	m_signals.clear();
	m_metadata.clear();
	// The networks referenced by the nodes were released with the nodes; the embedded ones go now
	m_embeddedAssets.clear();
	UpdateReferencedNetworks();
	m_ownPath.clear();
	MarkModified();
}

void NetworkImpl::CopyFrom( const NetworkImpl& source )
{
	if( &source == this )
	{
		return;
	}
	Clear();
	// Assets are embedded first, so that the copied references resolve to them
	for( const auto& [path, asset] : source.m_embeddedAssets )
	{
		// The source validated the file when it was embedded
		static_cast<void>( EmbedAsset( path, asset.file ) );
	}
	m_ownPath = source.m_ownPath;
	SetSkeleton( source.m_skeletonPath, source.m_skeletonName );
	m_parameters = source.m_parameters;
	m_signals = source.m_signals;
	m_metadata = source.m_metadata;
	m_rootGraph->CopyFrom( *source.m_rootGraph );
	MarkModified();
}

// Public classes

AnimationGraphBuilder::AnimationGraphBuilder( detail::AnimationGraphBuilderImpl& impl ) :
	m_impl( &impl )
{
}

AnimationGraphBuilder::~AnimationGraphBuilder() = default;

AnimationNodeId AnimationGraphBuilder::AddNode( AnimationNodeType type )
{
	return m_impl->AddNode( type );
}

bool AnimationGraphBuilder::RemoveNode( AnimationNodeId node )
{
	return m_impl->RemoveNode( node );
}

bool AnimationGraphBuilder::IsValid( AnimationNodeId node ) const
{
	return m_impl->IsValid( node );
}

std::vector<AnimationNodeId> AnimationGraphBuilder::GetNodes() const
{
	return m_impl->GetNodes();
}

const AnimationNode* AnimationGraphBuilder::GetNode( AnimationNodeId node ) const
{
	return m_impl->GetNode( node );
}

AnimationNodeId AnimationGraphBuilder::GetOutputNode() const
{
	return m_impl->GetOutputNode();
}

const std::vector<AnimationNodeId>& AnimationGraphBuilder::GetInterfaceInputs() const
{
	return m_impl->GetInterfaceInputs();
}

const std::vector<AnimationNodeId>& AnimationGraphBuilder::GetInterfaceOutputs() const
{
	return m_impl->GetInterfaceOutputs();
}

const AnimationGraphBuilder* AnimationGraphBuilder::GetParent() const
{
	const auto* graph = std::as_const( *m_impl ).GetParent();
	return graph != nullptr ? &graph->GetFacade() : nullptr;
}

bool AnimationGraphBuilder::HasInterface() const
{
	return m_impl->HasInterface();
}

const AnimationNetworkBuilder& AnimationGraphBuilder::GetNetwork() const
{
	return m_impl->GetNetwork().GetFacade();
}

ValidationResult AnimationGraphBuilder::SetNodeName( AnimationNodeId node, std::string_view name )
{
	return m_impl->SetNodeName( node, name );
}

uint32_t AnimationGraphBuilder::GetInputCount( AnimationNodeId node ) const
{
	return m_impl->GetInputCount( node );
}

uint32_t AnimationGraphBuilder::GetOutputCount( AnimationNodeId node ) const
{
	return m_impl->GetOutputCount( node );
}

AnimationSocketType AnimationGraphBuilder::GetInputType( AnimationSocketRef input ) const
{
	return m_impl->GetInputType( input );
}

AnimationSocketType AnimationGraphBuilder::GetOutputType( AnimationSocketRef output ) const
{
	return m_impl->GetOutputType( output );
}

std::string AnimationGraphBuilder::GetInputName( AnimationSocketRef input ) const
{
	return m_impl->GetInputName( input );
}

AnimationValueKind AnimationGraphBuilder::GetInputValueKind( AnimationSocketRef input ) const
{
	return m_impl->GetInputValueKind( input );
}

std::string AnimationGraphBuilder::GetOutputName( AnimationSocketRef output ) const
{
	return m_impl->GetOutputName( output );
}

ValidationResult AnimationGraphBuilder::Connect( AnimationSocketRef from, AnimationSocketRef to )
{
	return m_impl->Connect( from, to );
}

bool AnimationGraphBuilder::Disconnect( AnimationSocketRef to )
{
	return m_impl->Disconnect( to );
}

std::optional<AnimationSocketRef> AnimationGraphBuilder::GetConnection( AnimationSocketRef to ) const
{
	return m_impl->GetConnection( to );
}

const std::vector<AnimationEdge>& AnimationGraphBuilder::GetEdges() const
{
	return m_impl->GetEdges();
}

ValidationResult AnimationGraphBuilder::SetInputConstant( AnimationSocketRef input, float value )
{
	return m_impl->SetInputConstant( input, value );
}

ValidationResult AnimationGraphBuilder::SetAnimation( AnimationNodeId node, std::string_view assetPath, std::string_view animationName )
{
	return m_impl->SetAnimation( node, assetPath, animationName );
}

ValidationResult AnimationGraphBuilder::SetSyncGroup( AnimationNodeId node, std::string_view syncGroup )
{
	return m_impl->SetSyncGroup( node, syncGroup );
}

ValidationResult AnimationGraphBuilder::SetSyncRole( AnimationNodeId node, AnimationSyncRole role )
{
	return m_impl->SetSyncRole( node, role );
}

ValidationResult AnimationGraphBuilder::SetNetworkReference( AnimationNodeId node, std::string_view networkPath )
{
	return m_impl->SetNetworkReference( node, networkPath );
}

ValidationResult AnimationGraphBuilder::SetReferenceInputs( AnimationNodeId node, std::vector<AnimationReferenceInput> inputs )
{
	return m_impl->SetReferenceInputs( node, std::move( inputs ) );
}

ValidationResult AnimationGraphBuilder::RefreshReferenceInputs( AnimationNodeId node )
{
	return m_impl->RefreshReferenceInputs( node );
}

ValidationResult AnimationGraphBuilder::SetReferenceInputOverridden( AnimationSocketRef input, bool overridden )
{
	return m_impl->SetReferenceInputOverridden( input, overridden );
}

bool AnimationGraphBuilder::AreReferenceInputsOutOfDate( AnimationNodeId node ) const
{
	return m_impl->AreReferenceInputsOutOfDate( node );
}

ValidationResult AnimationGraphBuilder::SetBlend1D( AnimationNodeId node, AnimationBlend1DSettings settings )
{
	return m_impl->SetBlend1D( node, std::move( settings ) );
}

ValidationResult AnimationGraphBuilder::SetBlend2D( AnimationNodeId node, AnimationBlend2DSettings settings )
{
	return m_impl->SetBlend2D( node, std::move( settings ) );
}

ValidationResult AnimationGraphBuilder::SetAdditiveBlend( AnimationNodeId node, AnimationAdditiveBlendSettings settings )
{
	return m_impl->SetAdditiveBlend( node, settings );
}

ValidationResult AnimationGraphBuilder::SetAdditiveBlend1D( AnimationNodeId node, AnimationAdditiveBlend1DSettings settings )
{
	return m_impl->SetAdditiveBlend1D( node, std::move( settings ) );
}

ValidationResult AnimationGraphBuilder::SetAdditiveBlend2D( AnimationNodeId node, AnimationAdditiveBlend2DSettings settings )
{
	return m_impl->SetAdditiveBlend2D( node, std::move( settings ) );
}

ValidationResult AnimationGraphBuilder::SetRuntimeAnimationName( AnimationNodeId node, std::string_view name )
{
	return m_impl->SetRuntimeAnimationName( node, name );
}

ValidationResult AnimationGraphBuilder::SetPoseInputCount( AnimationNodeId node, uint32_t count )
{
	return m_impl->SetPoseInputCount( node, count );
}

ValidationResult AnimationGraphBuilder::SetRandomWeights( AnimationNodeId node, std::vector<float> weights )
{
	return m_impl->SetRandomWeights( node, std::move( weights ) );
}

ValidationResult AnimationGraphBuilder::SetRerollOnActivate( AnimationNodeId node, bool reroll )
{
	return m_impl->SetRerollOnActivate( node, reroll );
}

ValidationResult AnimationGraphBuilder::SetBoneMask( AnimationNodeId node, std::string_view maskName )
{
	return m_impl->SetBoneMask( node, maskName );
}

ValidationResult AnimationGraphBuilder::SetMaskCurveWeight( AnimationNodeId node, float weight )
{
	return m_impl->SetMaskCurveWeight( node, weight );
}

ValidationResult AnimationGraphBuilder::SetBoneWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight )
{
	return m_impl->SetBoneWeights( node, std::move( weights ), defaultWeight );
}

ValidationResult AnimationGraphBuilder::SetCurveWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight )
{
	return m_impl->SetCurveWeights( node, std::move( weights ), defaultWeight );
}

ValidationResult AnimationGraphBuilder::SetExpression( AnimationNodeId node, std::string_view expression, std::vector<std::string> inputNames )
{
	return m_impl->SetExpression( node, expression, std::move( inputNames ) );
}

ValidationResult AnimationGraphBuilder::SetParameter( AnimationNodeId node, uint32_t parameterIndex )
{
	return m_impl->SetParameter( node, parameterIndex );
}

ValidationResult AnimationGraphBuilder::SetInterfaceSocket( AnimationNodeId node, std::string_view name, AnimationSocketType type )
{
	return m_impl->SetInterfaceSocket( node, name, type );
}

AnimationGraphBuilder* AnimationGraphBuilder::GetSubgraph( AnimationNodeId node )
{
	auto* graph = m_impl->GetSubgraph( node );
	return graph != nullptr ? &graph->GetFacade() : nullptr;
}

const AnimationGraphBuilder* AnimationGraphBuilder::GetSubgraph( AnimationNodeId node ) const
{
	const auto* graph = std::as_const( *m_impl ).GetSubgraph( node );
	return graph != nullptr ? &graph->GetFacade() : nullptr;
}

uint32_t AnimationGraphBuilder::AddState( AnimationNodeId node, std::string_view name )
{
	return m_impl->AddState( node, name );
}

ValidationResult AnimationGraphBuilder::RemoveState( AnimationNodeId node, uint32_t state )
{
	return m_impl->RemoveState( node, state );
}

ValidationResult AnimationGraphBuilder::SetStateName( AnimationNodeId node, uint32_t state, std::string_view name )
{
	return m_impl->SetStateName( node, state, name );
}

ValidationResult AnimationGraphBuilder::SetStartState( AnimationNodeId node, uint32_t state )
{
	return m_impl->SetStartState( node, state );
}

ValidationResult AnimationGraphBuilder::SetResumeOnActivate( AnimationNodeId node, bool resume )
{
	return m_impl->SetResumeOnActivate( node, resume );
}

uint32_t AnimationGraphBuilder::AddTransition( AnimationNodeId node, const AnimationTransition& transition )
{
	return m_impl->AddTransition( node, transition );
}

ValidationResult AnimationGraphBuilder::SetTransition( AnimationNodeId node, uint32_t index, const AnimationTransition& transition )
{
	return m_impl->SetTransition( node, index, transition );
}

ValidationResult AnimationGraphBuilder::RemoveTransition( AnimationNodeId node, uint32_t index )
{
	return m_impl->RemoveTransition( node, index );
}

AnimationGraphBuilder* AnimationGraphBuilder::GetStateGraph( AnimationNodeId node, uint32_t state )
{
	auto* graph = m_impl->GetStateGraph( node, state );
	return graph != nullptr ? &graph->GetFacade() : nullptr;
}

const AnimationGraphBuilder* AnimationGraphBuilder::GetStateGraph( AnimationNodeId node, uint32_t state ) const
{
	const auto* graph = std::as_const( *m_impl ).GetStateGraph( node, state );
	return graph != nullptr ? &graph->GetFacade() : nullptr;
}

ValidationResult AnimationGraphBuilder::ValidateTransition( AnimationNodeId node, const AnimationTransition& transition ) const
{
	return m_impl->ValidateTransition( node, transition );
}

AnimationNetworkBuilder::AnimationNetworkBuilder( AnimationAssetLoader& loader ) :
	m_impl( std::make_unique<detail::AnimationNetworkBuilderImpl>( *this, loader ) )
{
}

AnimationNetworkBuilder::~AnimationNetworkBuilder() = default;

void AnimationNetworkBuilder::SetSkeleton( std::string_view assetPath, std::string_view skeletonName )
{
	m_impl->SetSkeleton( assetPath, skeletonName );
}

const std::string& AnimationNetworkBuilder::GetSkeletonPath() const
{
	return m_impl->GetSkeletonPath();
}

const std::string& AnimationNetworkBuilder::GetSkeletonName() const
{
	return m_impl->GetSkeletonName();
}

const Skeleton* AnimationNetworkBuilder::GetSkeleton() const
{
	return m_impl->GetSkeleton();
}

ValidationResult AnimationNetworkBuilder::EmbedAsset( std::string_view assetPath, std::vector<uint8_t> file )
{
	return m_impl->EmbedAsset( assetPath, std::move( file ) );
}

bool AnimationNetworkBuilder::RemoveEmbeddedAsset( std::string_view assetPath )
{
	return m_impl->RemoveEmbeddedAsset( assetPath );
}

std::vector<std::string> AnimationNetworkBuilder::GetEmbeddedAssetPaths() const
{
	return m_impl->GetEmbeddedAssetPaths();
}

const std::vector<uint8_t>* AnimationNetworkBuilder::GetEmbeddedAsset( std::string_view assetPath ) const
{
	return m_impl->GetEmbeddedAsset( assetPath );
}

void AnimationNetworkBuilder::SetOwnPath( std::string_view assetPath )
{
	m_impl->SetOwnPath( assetPath );
}

const std::string& AnimationNetworkBuilder::GetOwnPath() const
{
	return m_impl->GetOwnPath();
}

uint32_t AnimationNetworkBuilder::AddParameter( const AnimationParameter& parameter )
{
	return m_impl->AddParameter( parameter );
}

ValidationResult AnimationNetworkBuilder::SetParameter( uint32_t index, const AnimationParameter& parameter )
{
	return m_impl->SetParameter( index, parameter );
}

ValidationResult AnimationNetworkBuilder::RemoveParameter( uint32_t index )
{
	return m_impl->RemoveParameter( index );
}

uint32_t AnimationNetworkBuilder::FindParameter( std::string_view name ) const
{
	return m_impl->FindParameter( name );
}

const std::vector<AnimationParameter>& AnimationNetworkBuilder::GetParameters() const
{
	return m_impl->GetParameters();
}

uint32_t AnimationNetworkBuilder::AddSignal( const AnimationSignal& signal )
{
	return m_impl->AddSignal( signal );
}

ValidationResult AnimationNetworkBuilder::SetSignal( uint32_t index, const AnimationSignal& signal )
{
	return m_impl->SetSignal( index, signal );
}

ValidationResult AnimationNetworkBuilder::RemoveSignal( uint32_t index )
{
	return m_impl->RemoveSignal( index );
}

uint32_t AnimationNetworkBuilder::FindSignal( std::string_view name ) const
{
	return m_impl->FindSignal( name );
}

const std::vector<AnimationSignal>& AnimationNetworkBuilder::GetSignals() const
{
	return m_impl->GetSignals();
}

ValidationResult AnimationNetworkBuilder::ValidateSignalExpression( const std::vector<std::string>& argumentNames, std::string_view expression ) const
{
	return m_impl->ValidateSignalExpression( argumentNames, expression );
}

bool AnimationNetworkBuilder::SetMetadata( std::string_view key, std::string_view value )
{
	return m_impl->SetMetadata( key, value );
}

bool AnimationNetworkBuilder::RemoveMetadata( std::string_view key )
{
	return m_impl->RemoveMetadata( key );
}

const std::map<std::string, std::string, std::less<>>& AnimationNetworkBuilder::GetMetadata() const
{
	return m_impl->GetMetadata();
}

AnimationGraphBuilder& AnimationNetworkBuilder::GetRootGraph()
{
	return m_impl->GetRootGraph().GetFacade();
}

const AnimationGraphBuilder& AnimationNetworkBuilder::GetRootGraph() const
{
	return m_impl->GetRootGraph().GetFacade();
}

bool AnimationNetworkBuilder::HasPendingAssets() const
{
	return m_impl->HasPendingAssets();
}

std::vector<std::string> AnimationNetworkBuilder::GetErrors() const
{
	return m_impl->GetErrors();
}

std::vector<std::string> AnimationNetworkBuilder::GetWarnings() const
{
	return m_impl->GetWarnings();
}

bool AnimationNetworkBuilder::IsReady() const
{
	return m_impl->IsReady();
}

const cmf::Data* AnimationNetworkBuilder::GetAssetData( std::string_view assetPath ) const
{
	return m_impl->GetAssetData( assetPath );
}

const cam::MarkerFile* AnimationNetworkBuilder::GetAssetMarkers( std::string_view assetPath ) const
{
	return m_impl->GetAssetMarkers( assetPath );
}

const Animation* AnimationNetworkBuilder::GetAnimation( std::string_view assetPath, std::string_view animationName ) const
{
	return m_impl->GetAnimation( assetPath, animationName );
}

const can::NetworkData* AnimationNetworkBuilder::GetReferencedNetwork( std::string_view networkPath ) const
{
	return m_impl->GetReferencedNetwork( networkPath );
}

ValidationResult AnimationNetworkBuilder::Save( std::vector<uint8_t>& file ) const
{
	return m_impl->Save( file );
}

std::vector<AnimationGraphLayout> AnimationNetworkBuilder::GetSaveLayout() const
{
	return m_impl->GetSaveLayout();
}

std::vector<AnimationGraphLayout> AnimationNetworkBuilder::GetLayout() const
{
	return m_impl->GetLayout();
}

void AnimationNetworkBuilder::Clear()
{
	m_impl->Clear();
}

void AnimationNetworkBuilder::CopyFrom( const AnimationNetworkBuilder& source )
{
	m_impl->CopyFrom( *source.m_impl );
}

uint64_t AnimationNetworkBuilder::GetGeneration() const
{
	return m_impl->GetGeneration();
}
}
