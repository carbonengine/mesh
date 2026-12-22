// Copyright © 2026 CCP ehf.

#pragma once

#include <cmf/animationnetworkbuilder.h>
#include <cmf/animationnetworkdebugview.h>

#include <cstdint>
#include <map>

namespace canedit
{

/** Tracks the transitions of the StateMachine node shown in the editor as the preview takes them, to highlight them:
* a transition is active while it blends its states, and fades out for FADE_TIME seconds once it has finished.
* Transitions without a duration finish as they are taken, so they only fade out. */
class TransitionActivity
{
public:
	/** Seconds over which a finished transition fades out. */
	static constexpr double FADE_TIME = 0.5;

	/** How a transition is highlighted, see Get. */
	struct Highlight
	{
		/** The transition blends its states. */
		bool blending = false;
		/** Blending transitions: progress of the blend in [0, 1]. */
		float progress = 0.f;
		/** Finished transitions: strength of the highlight, from 1 when the transition finished to 0 after FADE_TIME. */
		float fade = 0.f;
	};

	/** @brief Updates the transitions from the state of a StateMachine node in the preview, once per frame.
	*
	* Nothing is highlighted while the machine doesn't contribute to the pose of the preview. Tracking starts over,
	* without highlighting the transitions taken before, when another machine is shown, the machine starts to contribute
	* or the preview replays the network (see PreviewController::GetReplayCount).
	* @param graph Graph containing the machine.
	* @param node The StateMachine node.
	* @param replayCount Replay count of the preview.
	* @param state State of the machine in the preview, or nullptr if the preview has none.
	* @param time Current time in seconds; finished transitions fade out in this time, not in the time of the preview.
	*/
	void Update( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint64_t replayCount, const cmf::AnimationNetworkDebugView::StateMachineState* state, double time );

	/** @brief Stops highlighting, for example while highlighting is turned off. */
	void Clear();

	/** @brief Returns how to highlight a transition at a time.
	* @param transition Index of the transition in AnimationStateMachineSettings::transitions.
	* @param time Current time, like the time passed to Update.
	*/
	[[nodiscard]] Highlight Get( uint32_t transition, double time ) const;

private:
	const cmf::AnimationGraphBuilder* m_graph = nullptr;
	cmf::AnimationNodeId m_node;
	uint64_t m_replayCount = 0;
	/** The last Update had the state of a contributing machine. */
	bool m_tracking = false;
	/** Number of transitions the machine had taken in the last Update. */
	uint32_t m_transitionCount = 0;
	/** Progress of the transitions blending in the last Update. */
	std::map<uint32_t, float> m_blending;
	/** Time each finished transition started to fade out. */
	std::map<uint32_t, double> m_fadeStarts;
};

}
