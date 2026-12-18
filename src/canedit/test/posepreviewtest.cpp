// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include "posePreview.h"

#include <cmf/animationnetworkinstance.h>

namespace canedittest
{
namespace
{

/** Time the networks are evaluated at, within the test animations. */
constexpr float EVALUATION_TIME = 1.f;
constexpr float TOLERANCE = 1e-4f;
constexpr float HALF = 0.5f;

/** A document whose network blends the Move and Lift animations, and a pose preview of it. */
struct PosePreviewFixture : public EditorFixture
{
	canedit::PosePreview preview{ loader };

	/** Adds AnimationSample nodes playing Move and Lift and a Blend node mixing them in a graph; returns the nodes. */
	struct Blend
	{
		cmf::AnimationNodeId move;
		cmf::AnimationNodeId lift;
		cmf::AnimationNodeId blend;
	};
	static Blend AddBlend( cmf::AnimationGraphBuilder& graph )
	{
		Blend nodes;
		nodes.move = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
		nodes.lift = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
		nodes.blend = graph.AddNode( cmf::AnimationNodeType::Blend );
		EXPECT_TRUE( graph.SetAnimation( nodes.move, CHARACTER_REFERENCE, networktest::MOVE_ANIMATION ) );
		EXPECT_TRUE( graph.SetAnimation( nodes.lift, CHARACTER_REFERENCE, networktest::LIFT_ANIMATION ) );
		EXPECT_TRUE( graph.Connect( { nodes.move, 0 }, { nodes.blend, 0 } ) );
		EXPECT_TRUE( graph.Connect( { nodes.lift, 0 }, { nodes.blend, 1 } ) );
		EXPECT_TRUE( graph.SetInputConstant( { nodes.blend, 2 }, HALF ) );
		return nodes;
	}

	/** Adds a StateMachine node connected to the root Output node, with a state playing Move and a state playing Lift,
	* and a transition from the Lift state back to the Move state that is taken right away. Returns the
	* AnimationSample nodes of the states. */
	std::vector<cmf::AnimationNodeId> AddStateMachine( cmf::AnimationNodeId& machine )
	{
		machine = Root().AddNode( cmf::AnimationNodeType::StateMachine );
		EXPECT_TRUE( Root().Connect( { machine, 0 }, { Output(), 0 } ) );
		std::vector<cmf::AnimationNodeId> samples;
		for( const auto* animation : { networktest::MOVE_ANIMATION, networktest::LIFT_ANIMATION } )
		{
			auto& graph = *Root().GetStateGraph( machine, Root().AddState( machine, animation ) );
			samples.push_back( graph.AddNode( cmf::AnimationNodeType::AnimationSample ) );
			EXPECT_TRUE( graph.SetAnimation( samples.back(), CHARACTER_REFERENCE, animation ) );
			EXPECT_TRUE( graph.Connect( { samples.back(), 0 }, { graph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
		}
		cmf::AnimationTransition transition;
		transition.fromState = 1;
		transition.toState = 0;
		transition.expression = "1";
		EXPECT_NE( Root().AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
		return samples;
	}

	/** Evaluates the network of the preview and returns its pose. */
	cmf::SkeletonPose Evaluate()
	{
		cmf::AnimationNetwork network( loader );
		EXPECT_TRUE( network.Load( networktest::SaveNetwork( preview.GetNetwork() ) ) );
		cmf::SkeletonPose pose;
		if( !network.IsReady() )
		{
			ADD_FAILURE() << "the preview network can't be evaluated";
			return pose;
		}
		cmf::AnimationNetworkInstance instance( network );
		// States are entered in the first update, at their time 0
		instance.Update( 0.f );
		instance.Update( EVALUATION_TIME );
		EXPECT_TRUE( instance.Evaluate() );
		instance.GetPose( pose );
		return pose;
	}

	/** Checks that a pose is the pose of the Lift animation alone. */
	static void ExpectLiftPose( const cmf::SkeletonPose& pose )
	{
		ASSERT_EQ( pose.boneTransforms.size(), networktest::BONE_COUNT );
		EXPECT_NEAR( pose.boneTransforms[networktest::LEAF_BONE].position.y, networktest::LiftPosition( EVALUATION_TIME ).y, TOLERANCE );
		EXPECT_NEAR( pose.boneTransforms[networktest::CHILD_BONE].position.x, 0.f, TOLERANCE ) << "Move is not blended in";
	}
};

}

TEST_F( PosePreviewFixture, ShowsAnOutputOfTheRootGraph )
{
	const auto nodes = AddBlend( Root() );
	ASSERT_TRUE( Root().Connect( { nodes.blend, 0 }, { Output(), 0 } ) );

	const canedit::ShownPose pose{ {}, { nodes.lift, 0 } };
	EXPECT_TRUE( canedit::IsShownPoseValid( document, pose ) );
	const auto result = preview.Build( document, pose );
	ASSERT_TRUE( result ) << result.error;
	ExpectLiftPose( Evaluate() );

	EXPECT_TRUE( preview.IsNodeUsed( Root(), nodes.lift ) );
	EXPECT_TRUE( preview.IsNodeUsed( Root(), Output() ) );
	EXPECT_FALSE( preview.IsNodeUsed( Root(), nodes.move ) );
	EXPECT_FALSE( preview.IsNodeUsed( Root(), nodes.blend ) );
	EXPECT_EQ( Root().GetConnection( { Output(), 0 } ), ( cmf::AnimationSocketRef{ nodes.blend, 0 } ) ) << "the document is unchanged";
	EXPECT_TRUE( document.IsNodeUsed( Root(), nodes.move ) );
}

TEST_F( PosePreviewFixture, ShowsAnUnconnectedOutput )
{
	const auto nodes = AddBlend( Root() );
	ASSERT_TRUE( Root().Connect( { nodes.move, 0 }, { Output(), 0 } ) );
	ASSERT_TRUE( Root().Disconnect( { nodes.blend, 1 } ) );

	const canedit::ShownPose pose{ {}, { nodes.lift, 0 } };
	EXPECT_TRUE( canedit::IsShownPoseValid( document, pose ) );
	const auto result = preview.Build( document, pose );
	ASSERT_TRUE( result ) << result.error;
	ExpectLiftPose( Evaluate() );

	EXPECT_TRUE( preview.IsNodeUsed( Root(), nodes.lift ) );
	EXPECT_FALSE( preview.IsNodeUsed( Root(), nodes.move ) );
	EXPECT_FALSE( document.IsNodeUsed( Root(), nodes.lift ) ) << "the document is unchanged";
}

TEST_F( PosePreviewFixture, ShowsAnOutputInASubgraph )
{
	const auto subgraphNode = Root().AddNode( cmf::AnimationNodeType::Subgraph );
	auto& subgraph = *Root().GetSubgraph( subgraphNode );
	const auto nodes = AddBlend( subgraph );
	const auto subgraphOutput = subgraph.AddNode( cmf::AnimationNodeType::Output );
	ASSERT_TRUE( subgraph.SetInterfaceSocket( subgraphOutput, "pose", cmf::AnimationSocketType::Pose ) );
	ASSERT_TRUE( subgraph.Connect( { nodes.blend, 0 }, { subgraphOutput, 0 } ) );
	ASSERT_TRUE( Root().Connect( { subgraphNode, 0 }, { Output(), 0 } ) );

	const auto result = preview.Build( document, { { { subgraphNode, canedit::NO_STATE } }, { nodes.lift, 0 } } );
	ASSERT_TRUE( result ) << result.error;
	ExpectLiftPose( Evaluate() );

	EXPECT_TRUE( preview.IsNodeUsed( Root(), subgraphNode ) );
	EXPECT_TRUE( preview.IsNodeUsed( subgraph, nodes.lift ) );
	EXPECT_FALSE( preview.IsNodeUsed( subgraph, nodes.move ) );
	EXPECT_FALSE( preview.IsNodeUsed( subgraph, nodes.blend ) );
	EXPECT_FALSE( preview.IsNodeUsed( subgraph, subgraphOutput ) ) << "the other outputs of the subgraph are not evaluated";
	EXPECT_EQ( subgraph.GetInterfaceOutputs(), std::vector<cmf::AnimationNodeId>{ subgraphOutput } ) << "the document is unchanged";
}

TEST_F( PosePreviewFixture, ShowsAnOutputInAStateWithoutLeavingIt )
{
	cmf::AnimationNodeId machine;
	const auto samples = AddStateMachine( machine );
	ASSERT_EQ( samples.size(), 2u );

	const auto result = preview.Build( document, { { { machine, 1 } }, { samples[1], 0 } } );
	ASSERT_TRUE( result ) << result.error;
	ExpectLiftPose( Evaluate() );

	EXPECT_TRUE( preview.IsNodeUsed( *Root().GetStateGraph( machine, 1 ), samples[1] ) );
	EXPECT_FALSE( preview.IsNodeUsed( *Root().GetStateGraph( machine, 0 ), samples[0] ) ) << "the state is never entered";
	EXPECT_EQ( preview.GetPinnedState( Root(), machine ), 1u );
	const auto& settings = *Root().GetSettings<cmf::AnimationStateMachineSettings>( machine );
	EXPECT_EQ( settings.transitions.size(), 1u ) << "the document is unchanged";
	EXPECT_EQ( settings.startState, 0u );
}

TEST_F( PosePreviewFixture, LocationsMatchTheDebugViewOfThePreview )
{
	const auto nodes = AddBlend( Root() );
	ASSERT_TRUE( Root().Connect( { nodes.blend, 0 }, { Output(), 0 } ) );
	ASSERT_TRUE( preview.Build( document, { {}, { nodes.lift, 0 } } ) );

	cmf::AnimationNetwork network( loader );
	ASSERT_TRUE( network.Load( networktest::SaveNetwork( preview.GetNetwork() ) ) );
	cmf::AnimationNetworkInstance instance( network );
	instance.Update( EVALUATION_TIME );
	ASSERT_TRUE( instance.Evaluate() );
	const auto location = preview.LocateExported( Root(), nodes.lift ).value_or( canedit::NodeLocation{ cmf::can::NO_INDEX, cmf::can::NO_INDEX } );
	cmf::AnimationNetworkDebugView::SampleState state;
	EXPECT_TRUE( instance.GetDebugView().GetSampleState( location.graph, location.node, state ) );
	EXPECT_FALSE( preview.LocateExported( Root(), nodes.move ).has_value() );
}

TEST_F( PosePreviewFixture, InvalidShownPosesAreRejected )
{
	const auto nodes = AddBlend( Root() );
	const auto machine = Root().AddNode( cmf::AnimationNodeType::StateMachine );
	Root().AddState( machine, "Idle" );
	const auto parameter = Root().AddNode( cmf::AnimationNodeType::Parameter );

	EXPECT_FALSE( canedit::IsShownPoseValid( document, { {}, { nodes.lift, 1 } } ) ) << "the socket doesn't exist";
	EXPECT_FALSE( canedit::IsShownPoseValid( document, { {}, { parameter, 0 } } ) ) << "not a Pose output";
	EXPECT_FALSE( canedit::IsShownPoseValid( document, { { { machine, canedit::NO_STATE } }, { nodes.lift, 0 } } ) ) << "a state machine view";
	EXPECT_FALSE( preview.Build( document, { {}, { nodes.lift, 1 } } ) );
	EXPECT_FALSE( preview.IsBuilt() );
	EXPECT_FALSE( preview.IsNodeUsed( Root(), nodes.lift ) );
}

TEST_F( PosePreviewFixture, ShownPoseFollowsUndo )
{
	const auto nodes = AddBlend( Root() );
	ASSERT_TRUE( Root().Connect( { nodes.blend, 0 }, { Output(), 0 } ) );
	session.ShowPose( { {}, { nodes.lift, 0 } } );
	session.AddNode( cmf::AnimationNodeType::Blend, {} );
	ASSERT_TRUE( session.Undo() );
	ASSERT_TRUE( session.GetShownPose().has_value() );
	const auto& pose = *session.GetShownPose();
	EXPECT_TRUE( pose.graph.empty() );
	EXPECT_TRUE( canedit::IsShownPoseValid( document, pose ) );
	EXPECT_EQ( Root().GetNode( pose.output.node )->type, cmf::AnimationNodeType::AnimationSample );
	EXPECT_EQ( Root().GetConnection( { nodes.blend, 1 } ), pose.output ) << "the same node is shown";

	session.HidePose();
	EXPECT_FALSE( session.GetShownPose().has_value() );
	session.ShowPose( pose );
	session.Reset();
	EXPECT_FALSE( session.GetShownPose().has_value() );
}

}
