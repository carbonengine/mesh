// Copyright © 2026 CCP ehf.

#include "uiAnimationPlayback.h"
#include <imgui.h>

#include "cmf/bufferstreams.h"
#include "cmf/declutils.h"
#include "uiCustomWidgets.h"

const float BASE_ANIMATION_SELECTION_WIDTH = 120.0f;
/// Stepping from a keyframe must not find the same keyframe again
const float KEYFRAME_TOLERANCE = 1e-4f;

namespace
{
/***
* @brief Finds the keyframe next to a time: the closest knot of any curve of the animation after the time, or before it when stepping backwards.
* @return The time of that keyframe, or the end of the animation (the start when stepping backwards) when there is no keyframe in that direction.
*/
float FindAdjacentKeyframeTime( const cmf::Animation& animation, float time, bool forward )
{
	float result = forward ? animation.duration : 0.0f;
	for( const auto& curve : animation.curves )
	{
		cmf::VertexElement element = {};
		element.type = curve.knotType;
		element.elementCount = 1;
		const auto stride = cmf::GetVertexElementSize( element );
		if( stride == 0 )
		{
			continue;
		}
		const cmf::ConstBufferElementStream<float> knots{ element, curve.knots.data(), static_cast<uint32_t>( curve.knots.size() / stride ), stride };
		for( const float knot : knots )
		{
			const bool closer = forward ? knot > time + KEYFRAME_TOLERANCE && knot < result : knot < time - KEYFRAME_TOLERANCE && knot > result;
			if( closer )
			{
				result = knot;
			}
		}
	}
	return result;
}

/// Shows a plain text tooltip for the last item, without the printf style formatting of ImGui::SetItemTooltip
void ItemTooltip( const char* text )
{
	if( ImGui::BeginItemTooltip() )
	{
		ImGui::TextUnformatted( text );
		ImGui::EndTooltip();
	}
}
}

void UIAnimationPlayback::Render( AppState& appState )
{
	UpdateState( appState );

	const auto [width, height] = appState.windowSize.GetValue();

	const float playerHeight = UiConsts::AnimationPlayerHeight();
	ImGui::SetNextWindowPos( ImVec2( 0, static_cast<float>( height ) - playerHeight ), ImGuiCond_Always );
	ImGui::SetNextWindowSize( ImVec2( static_cast<float>( width ), playerHeight ), ImGuiCond_Always );
	if( ImGui::Begin( "##animationTitle", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize ) )
	{
		// animation selection
		std::vector<std::string> animationNames;
		std::vector<float> animationDuration;
		const auto& activeAnimationSource = appState.modelState.activeAnimationSource.GetValue();
		int32_t selectedAnimationIndex = -1;

		if( activeAnimationSource != nullptr && !activeAnimationSource->m_cmfData->animations.empty() )
		{
			// add the rest pose
			animationNames.push_back( "Rest Pose" );
			animationDuration.push_back( 0.0f );
			const auto& animations = activeAnimationSource->m_cmfData->animations;
			std::for_each( animations.begin(), animations.end(), [&animationNames, &animationDuration]( const cmf::Animation& animation ) {
				animationDuration.push_back( animation.duration );
				animationNames.push_back( cmf::ToStdString( animation.name ) );
			} );
			// Map currentAnimation to index: 0 = Rest Pose (""), 1..N = animations[0..N-1]
			if( appState.modelState.currentAnimation.GetValue().empty() )
			{
				selectedAnimationIndex = 0;
			}
			else
			{
				auto it = std::find_if( animations.begin(), animations.end(), [&appState]( const cmf::Animation& animation ) {
					return cmf::ToStdString( animation.name ) == appState.modelState.currentAnimation.GetValue();
				} );
				if( it != animations.end() )
				{
					selectedAnimationIndex = static_cast<int>( std::distance( animations.begin(), it ) ) + 1;
				}
				else
				{
					// couldn't find the animation, reset to rest pose
					selectedAnimationIndex = 0;
					m_playing = false;
					m_currentTime = 0.0f;
					m_duration = 0.0f;
					appState.modelState.currentAnimation.SetValue( "" );
					appState.modelState.currentAnimationTime.SetValue( m_currentTime );
				}
			}
		}

		ImGui::BeginDisabled( animationNames.empty() );

		ImGui::PushItemWidth( UiConsts::Scaled( BASE_ANIMATION_SELECTION_WIDTH ) );
		ImGui::ComboBox( "##animation", animationNames, selectedAnimationIndex, [&]( int32_t selectedIndex ) {
			m_playing = false;
			m_currentTime = 0.0f;
			m_duration = animationDuration[selectedIndex];
			if( selectedIndex == 0 )
			{
				// rest pose
				appState.modelState.currentAnimation.SetValue( "" );
			}
			else
			{
				appState.modelState.currentAnimation.SetValue( animationNames[selectedIndex] );
			}
			appState.modelState.currentAnimationTime.SetValue( m_currentTime );
		} );
		ImGui::PopItemWidth();
		ImGui::SetItemTooltip( "Select an animation to play" );

		ImGui::SameLine();

		// the selected animation, nullptr for the rest pose
		const cmf::Animation* selectedAnimation = nullptr;
		if( activeAnimationSource != nullptr && selectedAnimationIndex > 0 )
		{
			selectedAnimation = &activeAnimationSource->m_cmfData->animations[selectedAnimationIndex - 1];
		}

		// step to the previous keyframe, stepping pauses playback and holding the button keeps stepping
		ImGui::PushItemFlag( ImGuiItemFlags_ButtonRepeat, true );
		if( ImGui::FontAwesomeButton( ICON_FA_CHEVRON_LEFT, 0 ) && selectedAnimation != nullptr )
		{
			m_playing = false;
			m_currentTime = FindAdjacentKeyframeTime( *selectedAnimation, m_currentTime, false );
		}
		ImGui::PopItemFlag();
		ItemTooltip( "Step to the previous keyframe, hold to keep stepping" );
		ImGui::SameLine();

		// play/pause button
		if( ImGui::FontAwesomeButton( m_playing ? ICON_FA_PAUSE : ICON_FA_PLAY, 1 ) )
		{
			m_playing = !m_playing;

			if( m_currentTime == m_duration )
			{
				m_currentTime = 0.0f;
			}
		}

		ImGui::SameLine();

		// step to the next keyframe, stepping pauses playback and holding the button keeps stepping
		ImGui::PushItemFlag( ImGuiItemFlags_ButtonRepeat, true );
		if( ImGui::FontAwesomeButton( ICON_FA_CHEVRON_RIGHT, 2 ) && selectedAnimation != nullptr )
		{
			m_playing = false;
			m_currentTime = FindAdjacentKeyframeTime( *selectedAnimation, m_currentTime, true );
		}
		ImGui::PopItemFlag();
		ItemTooltip( "Step to the next keyframe, hold to keep stepping" );

		ImGui::SameLine();
		bool repeatPressed = m_repeat ? ImGui::FontAwesomeButton( ICON_FA_REPEAT, 3 ) : ImGui::FontAwesomeSlashedButton( ICON_FA_REPEAT, 3 );
		if( repeatPressed )
		{
			m_repeat = !m_repeat;
		}
		ImGui::SetItemTooltip( "Repeat the animation" );

		ImGui::SameLine();
		float availableWidth = ImGui::GetContentRegionAvail().x;
		ImGui::PushItemWidth( availableWidth );
		if( ImGui::SliderFloat( "##playbackSlider", &m_currentTime, 0.0f, m_duration ) )
		{
			appState.modelState.currentAnimationTime.SetValue( m_currentTime );
		}
		ImGui::SetItemTooltip( "%.3fs / %.3fs", m_currentTime, m_duration );
		ImGui::PopItemWidth();

		ImGui::EndDisabled();
		ImGui::SameLine();
	}
	ImGui::End();
}

void UIAnimationPlayback::OnModelLoaded( AppState& appState )
{
	m_playing = false;
	m_currentTime = 0.0f;
	m_duration = 0.0f;
	appState.modelState.currentAnimationTime.SetValue( m_currentTime );
}

void UIAnimationPlayback::UpdateState( AppState& appState )
{
	if( m_playing )
	{
		m_currentTime += ImGui::GetIO().DeltaTime;
		if( m_currentTime >= m_duration )
		{
			if( m_repeat )
			{
				m_currentTime = 0.0f;
			}
			else
			{
				m_currentTime = m_duration;
				m_playing = false;
			}
		}
	}
	appState.modelState.currentAnimationTime.SetValue( m_currentTime );
}