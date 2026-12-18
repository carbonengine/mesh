// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <cmath>
#include <cstddef>
#include <memory>

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float THREE_QUARTERS = 0.75f;
constexpr float ONE_AND_A_HALF = 1.5f;

constexpr const char* CHILD_PATH = "networks/child.can";
constexpr const char* MIDDLE_PATH = "networks/middle.can";
constexpr const char* TIME_PARAMETER = "time";

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

bool Contains( const std::vector<std::string>& messages, const std::string& text )
{
	return std::any_of( messages.begin(), messages.end(), [&text]( const std::string& message ) { return message.find( text ) != std::string::npos; } );
}

std::string Join( const std::vector<std::string>& messages )
{
	std::string result;
	for( const auto& message : messages )
	{
		result += message + "\n";
	}
	return result;
}

cmf::AnimationParameter MakeParameter( const char* name, float defaultValue )
{
	cmf::AnimationParameter parameter;
	parameter.name = name;
	parameter.defaultValue = defaultValue;
	parameter.minValue = -10.f; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): wide test range
	parameter.maxValue = 10.f; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): wide test range
	return parameter;
}

cmf::can::Header& GetHeader( std::vector<uint8_t>& file )
{
	return *reinterpret_cast<cmf::can::Header*>( file.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the file header
}

cmf::can::Networks& GetNetworks( std::vector<uint8_t>& file )
{
	return *reinterpret_cast<cmf::can::Networks*>( file.data() + GetHeader( file ).sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the network section
}

void UpdateCrc( std::vector<uint8_t>& file )
{
	constexpr size_t crcEnd = offsetof( cmf::can::Header, crc32 ) + sizeof( uint32_t );
	GetHeader( file ).crc32 = cmf::ComputeCrc32( file.data() + crcEnd, file.size() - crcEnd );
}

/** Builds a network that samples the Move animation at the time given by its "time" parameter, so that the position
* of the Child bone equals the parameter. */
std::vector<uint8_t> BuildTimeNetwork( FakeLoader& loader, float defaultTime, const char* skeletonName = SKELETON_NAME )
{
	cmf::AnimationNetworkBuilder builder( loader );
	builder.SetSkeleton( ASSET_PATH, skeletonName );
	auto& graph = builder.GetRootGraph();
	const auto output = graph.AddNode( cmf::AnimationNodeType::Output );
	const auto parameterIndex = builder.AddParameter( MakeParameter( TIME_PARAMETER, defaultTime ) );
	const auto parameter = graph.AddNode( cmf::AnimationNodeType::Parameter );
	ExpectOk( graph.SetParameter( parameter, parameterIndex ) );
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( sample, ASSET_PATH, MOVE_ANIMATION ) );
	ExpectOk( graph.Connect( { parameter, 0 }, { sample, 0 } ) );
	ExpectOk( graph.Connect( { sample, 0 }, { output, 0 } ) );
	return SaveNetwork( builder );
}

/** Builds a network whose output is a NetworkReference node playing the network at path, with its inputs matched to
* the parameters of the network. Inputs are forwarded from parameters of the same name if forwardParameters is set. */
std::vector<uint8_t> BuildReferencingNetwork( FakeLoader& loader, const char* path, bool forwardParameters )
{
	cmf::AnimationNetworkBuilder builder( loader );
	builder.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	auto& graph = builder.GetRootGraph();
	const auto output = graph.AddNode( cmf::AnimationNodeType::Output );
	const auto reference = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph.SetNetworkReference( reference, path ) );
	// Networks that are not available yet (to build reference cycles) have no inputs
	if( builder.GetReferencedNetwork( path ) != nullptr )
	{
		ExpectOk( graph.RefreshReferenceInputs( reference ) );
	}
	ExpectOk( graph.Connect( { reference, 0 }, { output, 0 } ) );
	if( forwardParameters )
	{
		for( uint32_t socket = 0; socket < graph.GetInputCount( reference ); ++socket )
		{
			const auto name = graph.GetInputName( { reference, socket } );
			const auto parameterIndex = builder.AddParameter( MakeParameter( name.c_str(), 0.f ) );
			const auto parameter = graph.AddNode( cmf::AnimationNodeType::Parameter );
			ExpectOk( graph.SetParameter( parameter, parameterIndex ) );
			ExpectOk( graph.Connect( { parameter, 0 }, { reference, socket } ) );
		}
	}
	return SaveNetwork( builder );
}

/** A network whose root graph outputs a NetworkReference node playing CHILD_PATH. */
struct ReferenceFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	std::unique_ptr<cmf::AnimationNetworkBuilder> builder = std::make_unique<cmf::AnimationNetworkBuilder>( loader );
	cmf::AnimationGraphBuilder* graph = &builder->GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNodeId reference;
	cmf::AnimationNetwork network{ loader };

	ReferenceFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		loader.AddNetwork( CHILD_PATH, BuildTimeNetwork( loader, HALF ) );
		output = SetUpNetwork( *builder );
		reference = graph->AddNode( cmf::AnimationNodeType::NetworkReference );
		ExpectOk( graph->Connect( { reference, 0 }, { output, 0 } ) );
	}

	void SetReference( const char* path ) const
	{
		ExpectOk( graph->SetNetworkReference( reference, path ) );
		ExpectOk( graph->RefreshReferenceInputs( reference ) );
	}

	void LoadNetwork()
	{
		const auto errors = builder->GetErrors();
		EXPECT_TRUE( errors.empty() ) << Join( errors );
		ExpectOk( network.Load( SaveNetwork( *builder ) ) );
		EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	}

	/** Returns the x position of the Child bone after evaluating a new instance. */
	[[nodiscard]] float EvaluateChildPosition( float deltaTime = 0.f ) const
	{
		cmf::AnimationNetworkInstance instance( network );
		instance.Update( deltaTime );
		EXPECT_TRUE( instance.Evaluate() );
		return instance.GetLocalTransforms()[CHILD_BONE].position.x;
	}
};

}

// Builder

TEST_F( ReferenceFixture, InputsComeFromTheParametersOfTheReferencedNetwork )
{
	SetReference( CHILD_PATH );
	ASSERT_EQ( graph->GetInputCount( reference ), 1u );
	EXPECT_EQ( graph->GetInputName( { reference, 0 } ), TIME_PARAMETER );
	EXPECT_EQ( graph->GetInputType( { reference, 0 } ), cmf::AnimationSocketType::Float );
	EXPECT_FLOAT_EQ( graph->GetNode( reference )->inputConstants[0], HALF );
	EXPECT_EQ( graph->GetOutputCount( reference ), 1u );
	EXPECT_EQ( graph->GetOutputType( { reference, 0 } ), cmf::AnimationSocketType::Pose );
	EXPECT_FALSE( graph->AreReferenceInputsOutOfDate( reference ) );
	EXPECT_NE( builder->GetReferencedNetwork( CHILD_PATH ), nullptr );
}

TEST_F( ReferenceFixture, SettingTheNetworkKeepsTheInputs )
{
	ExpectOk( graph->SetNetworkReference( reference, CHILD_PATH ) );
	EXPECT_EQ( graph->GetInputCount( reference ), 0u );
	EXPECT_TRUE( graph->AreReferenceInputsOutOfDate( reference ) );
	EXPECT_TRUE( Contains( builder->GetWarnings(), "don't match the parameters" ) );
}

TEST_F( ReferenceFixture, RefreshingKeepsEdgesConstantsAndOverridesByName )
{
	SetReference( CHILD_PATH );
	const auto parameterIndex = builder->AddParameter( MakeParameter( "hostTime", 0.f ) );
	const auto parameter = graph->AddNode( cmf::AnimationNodeType::Parameter );
	ExpectOk( graph->SetParameter( parameter, parameterIndex ) );
	ExpectOk( graph->Connect( { parameter, 0 }, { reference, 0 } ) );
	ExpectOk( graph->SetInputConstant( { reference, 0 }, ONE_AND_A_HALF ) );
	ExpectOk( graph->SetReferenceInputOverridden( { reference, 0 }, true ) );

	// The referenced network gets a parameter before "time"
	ExpectOk( graph->SetReferenceInputs( reference, { { "extra", false }, { TIME_PARAMETER, true } } ) );
	ASSERT_EQ( graph->GetInputCount( reference ), 2u );
	EXPECT_EQ( graph->GetInputName( { reference, 1 } ), TIME_PARAMETER );
	const auto connection = graph->GetConnection( { reference, 1 } );
	ASSERT_TRUE( connection.has_value() );
	EXPECT_EQ( connection.value_or( cmf::AnimationSocketRef{} ).node, parameter );
	EXPECT_FALSE( graph->GetConnection( { reference, 0 } ).has_value() );
	EXPECT_FLOAT_EQ( graph->GetNode( reference )->inputConstants[1], ONE_AND_A_HALF );
	EXPECT_TRUE( graph->AreReferenceInputsOutOfDate( reference ) );

	ExpectOk( graph->RefreshReferenceInputs( reference ) );
	ASSERT_EQ( graph->GetInputCount( reference ), 1u );
	EXPECT_TRUE( graph->GetConnection( { reference, 0 } ).has_value() );
	EXPECT_TRUE( graph->GetSettings<cmf::AnimationNetworkReferenceSettings>( reference )->inputs[0].overridden );
}

TEST_F( ReferenceFixture, InvalidInputsAreRejected )
{
	EXPECT_FALSE( graph->SetReferenceInputs( reference, { { "a", false }, { "a", false } } ) );
	EXPECT_FALSE( graph->SetReferenceInputs( reference, { { "", false } } ) );
	EXPECT_FALSE( graph->RefreshReferenceInputs( reference ) );
	EXPECT_FALSE( graph->SetReferenceInputOverridden( { reference, 0 }, true ) );
	EXPECT_FALSE( graph->SetNetworkReference( output, CHILD_PATH ) );
}

TEST_F( ReferenceFixture, UnmatchedInputsAreReported )
{
	SetReference( CHILD_PATH );
	ExpectOk( graph->SetReferenceInputs( reference, { { "renamed", true } } ) );
	EXPECT_TRUE( Contains( builder->GetWarnings(), "input 'renamed' doesn't match a parameter" ) );
}

TEST_F( ReferenceFixture, MissingNetworksAreReported )
{
	EXPECT_TRUE( Contains( builder->GetWarnings(), "no network is set" ) );
	ExpectOk( graph->SetNetworkReference( reference, "missing.can" ) );
	EXPECT_TRUE( Contains( builder->GetWarnings(), "failed to load network 'missing.can'" ) );
	EXPECT_TRUE( builder->GetErrors().empty() );
}

TEST_F( ReferenceFixture, InvalidNetworkFilesAreReported )
{
	auto file = BuildTimeNetwork( loader, HALF );
	file[file.size() - 1] ^= 1;
	loader.AddNetwork( "corrupt.can", file );
	ExpectOk( graph->SetNetworkReference( reference, "corrupt.can" ) );
	EXPECT_TRUE( Contains( builder->GetWarnings(), "failed to load network 'corrupt.can'" ) );
	EXPECT_EQ( builder->GetReferencedNetwork( "corrupt.can" ), nullptr );
	EXPECT_FALSE( cmf::can::ValidateFile( file.data(), file.size() ) );
}

TEST_F( ReferenceFixture, ReferenceCyclesAreErrors )
{
	// a.can references b.can, which references a.can
	loader.AddNetwork( "a.can", BuildReferencingNetwork( loader, "b.can", false ) );
	loader.AddNetwork( "b.can", BuildReferencingNetwork( loader, "a.can", false ) );
	loader.AddNetwork( "a.can", BuildReferencingNetwork( loader, "b.can", false ) );
	SetReference( "a.can" );
	EXPECT_TRUE( Contains( builder->GetErrors(), "network references form a cycle: 'a.can' -> 'b.can' -> 'a.can'" ) ) << Join( builder->GetErrors() );

	ExpectOk( network.Load( SaveNetwork( *builder ) ) );
	EXPECT_FALSE( network.IsReady() );
	EXPECT_TRUE( Contains( network.GetErrors(), "Network references form a cycle" ) ) << Join( network.GetErrors() );
}

TEST_F( ReferenceFixture, ReferencesToTheOwnPathAreCycles )
{
	loader.AddNetwork( "self.can", BuildReferencingNetwork( loader, "host.can", false ) );
	SetReference( "self.can" );
	EXPECT_TRUE( builder->GetErrors().empty() );
	builder->SetOwnPath( "host.can" );
	EXPECT_TRUE( Contains( builder->GetErrors(), "'self.can' -> 'host.can'" ) ) << Join( builder->GetErrors() );
}

TEST_F( ReferenceFixture, DifferentSkeletonsAreReported )
{
	loader.AddNetwork( "other.can", BuildTimeNetwork( loader, HALF, "OtherSkeleton" ) );
	SetReference( "other.can" );
	EXPECT_TRUE( Contains( builder->GetWarnings(), "uses a different skeleton" ) );
	ExpectOk( network.Load( SaveNetwork( *builder ) ) );
	EXPECT_TRUE( network.IsReady() );
	EXPECT_TRUE( Contains( network.GetWarnings(), "uses a different skeleton" ) );
}

TEST_F( ReferenceFixture, NetworksAreReleased )
{
	loader.AddNetwork( MIDDLE_PATH, BuildReferencingNetwork( loader, CHILD_PATH, true ) );
	SetReference( MIDDLE_PATH );
	// The networks referenced by referenced networks are loaded too
	EXPECT_EQ( loader.GetNetworkReferenceBalance( MIDDLE_PATH ), 1 );
	EXPECT_EQ( loader.GetNetworkReferenceBalance( CHILD_PATH ), 1 );
	LoadNetwork();
	EXPECT_EQ( loader.GetNetworkReferenceBalance( CHILD_PATH ), 2 );

	ExpectOk( graph->SetNetworkReference( reference, {} ) );
	EXPECT_EQ( loader.GetNetworkReferenceBalance( MIDDLE_PATH ), 1 );
	EXPECT_EQ( loader.GetNetworkReferenceBalance( CHILD_PATH ), 1 );
	ExpectOk( network.Load( SaveNetwork( *builder ) ) );
	EXPECT_EQ( loader.GetNetworkReferenceBalance( MIDDLE_PATH ), 0 );
	EXPECT_EQ( loader.GetNetworkReferenceBalance( CHILD_PATH ), 0 );
}

TEST_F( ReferenceFixture, DestroyingTheBuilderReleasesNetworks )
{
	SetReference( CHILD_PATH );
	builder.reset();
	EXPECT_EQ( loader.GetNetworkReferenceBalance( CHILD_PATH ), 0 );
}

// Embedding

TEST_F( ReferenceFixture, EmbeddedNetworksAreStoredInTheFile )
{
	ExpectOk( builder->EmbedAsset( CHILD_PATH, BuildTimeNetwork( loader, HALF ) ) );
	SetReference( CHILD_PATH );
	auto file = SaveNetwork( *builder );
	const auto& networks = GetNetworks( file );
	ASSERT_EQ( networks.networks.size(), 2u );
	EXPECT_TRUE( networks.networks[1].skeleton.empty() );
	EXPECT_EQ( networks.networks[0].graphs[0].networkReferenceNodes[0].embeddedNetwork, 1u );

	const auto requests = loader.GetNetworkRequests().size();
	ExpectOk( network.Load( file ) );
	EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_EQ( loader.GetNetworkRequests().size(), requests );
	EXPECT_NEAR( EvaluateChildPosition(), HALF, EPSILON );
}

TEST_F( ReferenceFixture, EmbeddingFollowsReferencesOfEmbeddedNetworksPerPath )
{
	const auto middle = BuildReferencingNetwork( loader, CHILD_PATH, true );
	ExpectOk( builder->EmbedAsset( MIDDLE_PATH, middle ) );
	SetReference( MIDDLE_PATH );
	{
		// Only the middle network is embedded; it still references the child network externally
		auto file = SaveNetwork( *builder );
		const auto& networks = GetNetworks( file );
		ASSERT_EQ( networks.networks.size(), 2u );
		const auto& childReference = networks.networks[1].graphs[0].networkReferenceNodes[0];
		EXPECT_EQ( childReference.embeddedNetwork, cmf::can::NO_INDEX );
		EXPECT_NE( childReference.assetIndex, cmf::can::NO_INDEX );
	}
	ExpectOk( builder->EmbedAsset( CHILD_PATH, BuildTimeNetwork( loader, HALF ) ) );
	auto file = SaveNetwork( *builder );
	const auto& networks = GetNetworks( file );
	ASSERT_EQ( networks.networks.size(), 3u );
	EXPECT_EQ( networks.networks[1].graphs[0].networkReferenceNodes[0].embeddedNetwork, 2u );

	const auto requests = loader.GetNetworkRequests().size();
	ExpectOk( network.Load( file ) );
	EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_EQ( loader.GetNetworkRequests().size(), requests );
	// The inputs of the middle network default to 0 and are forwarded to the child network
	EXPECT_NEAR( EvaluateChildPosition(), 0.f, EPSILON );
}

TEST_F( ReferenceFixture, NetworksEmbeddedInEmbeddedFilesAreKept )
{
	// The middle file embeds the child network itself
	cmf::AnimationNetworkBuilder middle( loader );
	middle.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	ExpectOk( middle.EmbedAsset( CHILD_PATH, BuildTimeNetwork( loader, THREE_QUARTERS ) ) );
	auto& middleGraph = middle.GetRootGraph();
	const auto middleOutput = middleGraph.AddNode( cmf::AnimationNodeType::Output );
	const auto middleReference = middleGraph.AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( middleGraph.SetNetworkReference( middleReference, CHILD_PATH ) );
	ExpectOk( middleGraph.RefreshReferenceInputs( middleReference ) );
	ExpectOk( middleGraph.Connect( { middleReference, 0 }, { middleOutput, 0 } ) );

	ExpectOk( builder->EmbedAsset( MIDDLE_PATH, SaveNetwork( middle ) ) );
	SetReference( MIDDLE_PATH );
	auto file = SaveNetwork( *builder );
	ASSERT_EQ( GetNetworks( file ).networks.size(), 3u );
	ExpectOk( network.Load( file ) );
	EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_NEAR( EvaluateChildPosition(), THREE_QUARTERS, EPSILON );
}

TEST_F( ReferenceFixture, IdenticalEmbeddedFilesAreStoredOnce )
{
	const auto child = BuildTimeNetwork( loader, HALF );
	ExpectOk( builder->EmbedAsset( CHILD_PATH, child ) );
	ExpectOk( builder->EmbedAsset( "copy.can", child ) );
	SetReference( CHILD_PATH );
	const auto copy = graph->AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph->SetNetworkReference( copy, "copy.can" ) );
	const auto blend = graph->AddNode( cmf::AnimationNodeType::Blend );
	EXPECT_TRUE( graph->Disconnect( { output, 0 } ) );
	ExpectOk( graph->Connect( { reference, 0 }, { blend, 0 } ) );
	ExpectOk( graph->Connect( { copy, 0 }, { blend, 1 } ) );
	ExpectOk( graph->Connect( { blend, 0 }, { output, 0 } ) );
	auto file = SaveNetwork( *builder );
	EXPECT_EQ( GetNetworks( file ).networks.size(), 2u );
}

TEST_F( ReferenceFixture, EmbeddedCycleAreRejectedWhenSaving )
{
	ExpectOk( builder->EmbedAsset( "a.can", BuildReferencingNetwork( loader, "b.can", false ) ) );
	ExpectOk( builder->EmbedAsset( "b.can", BuildReferencingNetwork( loader, "a.can", false ) ) );
	SetReference( "a.can" );
	std::vector<uint8_t> file;
	const auto result = builder->Save( file );
	EXPECT_FALSE( result );
	EXPECT_NE( result.error.find( "cycle" ), std::string::npos );
}

// Runtime

TEST_F( ReferenceFixture, UnconnectedInputsUseTheDefaultOfTheReferencedParameter )
{
	SetReference( CHILD_PATH );
	ExpectOk( graph->SetInputConstant( { reference, 0 }, ONE_AND_A_HALF ) );
	LoadNetwork();
	EXPECT_NEAR( EvaluateChildPosition(), HALF, EPSILON );
}

TEST_F( ReferenceFixture, OverriddenInputsUseTheirConstant )
{
	SetReference( CHILD_PATH );
	ExpectOk( graph->SetInputConstant( { reference, 0 }, ONE_AND_A_HALF ) );
	ExpectOk( graph->SetReferenceInputOverridden( { reference, 0 }, true ) );
	LoadNetwork();
	EXPECT_NEAR( EvaluateChildPosition(), ONE_AND_A_HALF, EPSILON );
}

TEST_F( ReferenceFixture, ConnectedInputsFeedTheReferencedParameter )
{
	SetReference( CHILD_PATH );
	const auto parameterIndex = builder->AddParameter( MakeParameter( "hostTime", 0.f ) );
	const auto parameter = graph->AddNode( cmf::AnimationNodeType::Parameter );
	ExpectOk( graph->SetParameter( parameter, parameterIndex ) );
	ExpectOk( graph->Connect( { parameter, 0 }, { reference, 0 } ) );
	LoadNetwork();

	cmf::AnimationNetworkInstance instance( network );
	EXPECT_EQ( instance.FindParameter( TIME_PARAMETER ), cmf::AnimationNetworkInstance::INVALID_PARAMETER );
	instance.SetParameter( instance.FindParameter( "hostTime" ), QUARTER );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_NEAR( instance.GetLocalTransforms()[CHILD_BONE].position.x, QUARTER, EPSILON );
}

TEST_F( ReferenceFixture, DefaultsAreReadFromTheLoadedNetwork )
{
	SetReference( CHILD_PATH );
	const auto file = SaveNetwork( *builder );
	loader.AddNetwork( CHILD_PATH, BuildTimeNetwork( loader, THREE_QUARTERS ) );
	ExpectOk( network.Load( file ) );
	ASSERT_TRUE( network.IsReady() );
	EXPECT_NEAR( EvaluateChildPosition(), THREE_QUARTERS, EPSILON );
}

TEST_F( ReferenceFixture, NestedReferencesForwardParameters )
{
	loader.AddNetwork( MIDDLE_PATH, BuildReferencingNetwork( loader, CHILD_PATH, true ) );
	SetReference( MIDDLE_PATH );
	ExpectOk( graph->SetInputConstant( { reference, 0 }, QUARTER ) );
	ExpectOk( graph->SetReferenceInputOverridden( { reference, 0 }, true ) );
	LoadNetwork();
	EXPECT_NEAR( EvaluateChildPosition(), QUARTER, EPSILON );
}

TEST_F( ReferenceFixture, EveryReferenceHasItsOwnState )
{
	// The child network plays the Move animation with its playhead at the speed of its "speed" parameter
	cmf::AnimationNetworkBuilder child( loader );
	child.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	auto& childGraph = child.GetRootGraph();
	const auto childOutput = childGraph.AddNode( cmf::AnimationNodeType::Output );
	const auto speed = childGraph.AddNode( cmf::AnimationNodeType::Parameter );
	ExpectOk( childGraph.SetParameter( speed, child.AddParameter( MakeParameter( "speed", 1.f ) ) ) );
	const auto sample = childGraph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( childGraph.SetAnimation( sample, ASSET_PATH, MOVE_ANIMATION ) );
	ExpectOk( childGraph.Connect( { speed, 0 }, { sample, 2 } ) );
	ExpectOk( childGraph.Connect( { sample, 0 }, { childOutput, 0 } ) );
	loader.AddNetwork( "speed.can", SaveNetwork( child ) );

	// Blend a reference playing at speed 1 with one that doesn't move
	SetReference( "speed.can" );
	const auto still = graph->AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph->SetNetworkReference( still, "speed.can" ) );
	ExpectOk( graph->RefreshReferenceInputs( still ) );
	ExpectOk( graph->SetInputConstant( { still, 0 }, 0.f ) );
	ExpectOk( graph->SetReferenceInputOverridden( { still, 0 }, true ) );
	const auto blend = graph->AddNode( cmf::AnimationNodeType::Blend );
	ExpectOk( graph->SetInputConstant( { blend, 2 }, HALF ) );
	EXPECT_TRUE( graph->Disconnect( { output, 0 } ) );
	ExpectOk( graph->Connect( { reference, 0 }, { blend, 0 } ) );
	ExpectOk( graph->Connect( { still, 0 }, { blend, 1 } ) );
	ExpectOk( graph->Connect( { blend, 0 }, { output, 0 } ) );
	LoadNetwork();
	EXPECT_NEAR( EvaluateChildPosition( HALF ), QUARTER, EPSILON );
}

TEST_F( ReferenceFixture, StateMachinesOfReferencedNetworksUseTheirParameters )
{
	// The child network switches from the rest pose to the Move animation at time 1 when its "go" parameter is set
	cmf::AnimationNetworkBuilder child( loader );
	child.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	ASSERT_NE( child.AddParameter( MakeParameter( "go", 0.f ) ), cmf::AnimationNetworkBuilder::INVALID_PARAMETER );
	auto& childGraph = child.GetRootGraph();
	const auto childOutput = childGraph.AddNode( cmf::AnimationNodeType::Output );
	const auto machine = childGraph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto idle = childGraph.AddState( machine, "Idle" );
	auto& idleGraph = *childGraph.GetStateGraph( machine, idle );
	ExpectOk( idleGraph.Connect( { idleGraph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { idleGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	const auto move = childGraph.AddState( machine, "Move" );
	auto& moveGraph = *childGraph.GetStateGraph( machine, move );
	const auto moveSample = moveGraph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( moveGraph.SetAnimation( moveSample, ASSET_PATH, MOVE_ANIMATION ) );
	ExpectOk( moveGraph.SetInputConstant( { moveSample, 0 }, 1.f ) );
	const auto time = moveGraph.AddNode( cmf::AnimationNodeType::Expression );
	ExpectOk( moveGraph.SetExpression( time, "1", {} ) );
	ExpectOk( moveGraph.Connect( { time, 0 }, { moveSample, 0 } ) );
	ExpectOk( moveGraph.Connect( { moveSample, 0 }, { moveGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	cmf::AnimationTransition transition;
	transition.fromState = idle;
	transition.toState = move;
	transition.expression = "go > 0.5";
	ASSERT_NE( childGraph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	ExpectOk( childGraph.Connect( { machine, 0 }, { childOutput, 0 } ) );
	EXPECT_TRUE( child.GetErrors().empty() ) << Join( child.GetErrors() );
	loader.AddNetwork( "machine.can", SaveNetwork( child ) );

	SetReference( "machine.can" );
	const auto parameterIndex = builder->AddParameter( MakeParameter( "hostGo", 0.f ) );
	const auto parameter = graph->AddNode( cmf::AnimationNodeType::Parameter );
	ExpectOk( graph->SetParameter( parameter, parameterIndex ) );
	ExpectOk( graph->Connect( { parameter, 0 }, { reference, 0 } ) );
	LoadNetwork();

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( QUARTER );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_NEAR( instance.GetLocalTransforms()[CHILD_BONE].position.x, 0.f, EPSILON );
	instance.SetParameter( instance.FindParameter( "hostGo" ), 1.f );
	instance.Update( QUARTER );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_NEAR( instance.GetLocalTransforms()[CHILD_BONE].position.x, 1.f, EPSILON );
}

TEST_F( ReferenceFixture, ExternalNetworksMayLoadLater )
{
	SetReference( CHILD_PATH );
	const auto file = SaveNetwork( *builder );
	loader.SetDeferred( true );
	ExpectOk( network.Load( file ) );
	EXPECT_TRUE( network.HasPendingAssets() );
	EXPECT_FALSE( network.IsReady() );
	// Completing the child network requests its animation asset, which completes on the next call
	loader.Complete();
	loader.Complete();
	EXPECT_FALSE( network.HasPendingAssets() );
	EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_NEAR( EvaluateChildPosition(), HALF, EPSILON );
}

TEST_F( ReferenceFixture, MissingNetworksPlayTheRestPose )
{
	ExpectOk( graph->SetNetworkReference( reference, "missing.can" ) );
	LoadNetwork();
	EXPECT_TRUE( Contains( network.GetWarnings(), "failed to load network 'missing.can'" ) );
	EXPECT_NEAR( EvaluateChildPosition(), 0.f, EPSILON );
}

TEST_F( ReferenceFixture, LoadersWithoutNetworkSupportPlayTheRestPose )
{
	// A loader that only implements the CMF functions
	class CmfLoader : public cmf::AnimationAssetLoader
	{
	public:
		explicit CmfLoader( const cmf::Data* data ) :
			m_data( data )
		{
		}
		void RequestLoadCmf( std::string_view /*path*/, CmfCallback onLoaded ) override
		{
			onLoaded( m_data );
		}
		void ReleaseCmf( std::string_view /*path*/ ) override
		{
		}

	private:
		const cmf::Data* m_data;
	};
	SetReference( CHILD_PATH );
	CmfLoader cmfLoader( &asset.data );
	cmf::AnimationNetwork cmfNetwork( cmfLoader );
	ExpectOk( cmfNetwork.Load( SaveNetwork( *builder ) ) );
	EXPECT_TRUE( cmfNetwork.IsReady() );
	EXPECT_TRUE( Contains( cmfNetwork.GetWarnings(), "failed to load network" ) );
}

TEST_F( ReferenceFixture, ErrorsOfReferencedNetworksAreWarnings )
{
	// The referenced network has no node connected to its Output node
	cmf::AnimationNetworkBuilder broken( loader );
	broken.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	broken.GetRootGraph().AddNode( cmf::AnimationNodeType::Output );
	loader.AddNetwork( "broken.can", SaveNetwork( broken ) );
	ExpectOk( graph->SetNetworkReference( reference, "broken.can" ) );
	LoadNetwork();
	EXPECT_TRUE( Contains( network.GetWarnings(), "input 'pose' is not connected (the node plays the rest pose)" ) ) << Join( network.GetWarnings() );
	EXPECT_NEAR( EvaluateChildPosition(), 0.f, EPSILON );
}

TEST_F( ReferenceFixture, InvalidExpressionsOfReferencedNetworksAreWarnings )
{
	cmf::AnimationNetworkBuilder child( loader );
	child.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	auto& childGraph = child.GetRootGraph();
	const auto machine = childGraph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto state = childGraph.AddState( machine, "Idle" );
	auto& stateGraph = *childGraph.GetStateGraph( machine, state );
	ExpectOk( stateGraph.Connect( { stateGraph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { stateGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	cmf::AnimationTransition transition;
	transition.expression = "unknownParameter > 1";
	ASSERT_NE( childGraph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	ExpectOk( childGraph.Connect( { machine, 0 }, { childGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	loader.AddNetwork( "invalid.can", SaveNetwork( child ) );
	ExpectOk( graph->SetNetworkReference( reference, "invalid.can" ) );
	LoadNetwork();
	EXPECT_TRUE( Contains( network.GetWarnings(), "invalid expression 'unknownParameter > 1'" ) ) << Join( network.GetWarnings() );
}

// Format

TEST_F( ReferenceFixture, InvalidReferenceIndicesAreRejected )
{
	ExpectOk( builder->EmbedAsset( CHILD_PATH, BuildTimeNetwork( loader, HALF ) ) );
	SetReference( CHILD_PATH );
	const auto valid = SaveNetwork( *builder );
	const auto expectRejected = [this, &valid]( const auto& modify, const std::string& error ) {
		auto file = valid;
		modify( GetNetworks( file ).networks[0].graphs[0].networkReferenceNodes[0] );
		UpdateCrc( file );
		const auto result = network.Load( file );
		EXPECT_FALSE( result );
		EXPECT_NE( result.error.find( error ), std::string::npos ) << result.error;
	};
	expectRejected( []( cmf::can::NetworkReferenceNode& node ) { node.embeddedNetwork = 2; }, "invalid embedded network index" );
	expectRejected( []( cmf::can::NetworkReferenceNode& node ) { node.embeddedNetwork = 0; }, "Network references form a cycle" );
	expectRejected( []( cmf::can::NetworkReferenceNode& node ) { node.assetIndex = 0; }, "both external and embedded" );
	expectRejected( []( cmf::can::NetworkReferenceNode& node ) { node.inputs[0].name.byteSize = 0; }, "unique and not empty" );
}

TEST_F( ReferenceFixture, AssetsMustNotBeBothNetworksAndCmfFiles )
{
	SetReference( CHILD_PATH );
	auto file = SaveNetwork( *builder );
	auto& data = GetNetworks( file ).networks[0];
	// Asset 0 is the skeleton
	data.graphs[0].networkReferenceNodes[0].assetIndex = 0;
	UpdateCrc( file );
	const auto result = network.Load( file );
	EXPECT_FALSE( result );
	EXPECT_NE( result.error.find( "both as a network and as a CMF file" ), std::string::npos ) << result.error;
}

}
