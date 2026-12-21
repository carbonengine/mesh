// Copyright © 2026 CCP ehf.

#include "animationSource.h"

#include <algorithm>

namespace animmarkup
{

void AnimationSource::Update( const editorcommon::FileAssetLoader& loader, const std::string& cmfPath, const std::string& animationName )
{
	if( m_loaded && cmfPath == m_cmfPath && animationName == m_animationName )
	{
		return;
	}
	if( !m_loaded || cmfPath != m_cmfPath )
	{
		m_file.reset();
		m_animationNames.clear();
		m_error.clear();
		if( cmfPath.empty() )
		{
			m_error = "Set the CMF file of the animation";
		}
		else
		{
			m_file = loader.LoadUnmanaged( cmfPath, m_error );
		}
		if( m_file )
		{
			for( const auto& animation : m_file->GetData().animations )
			{
				m_animationNames.push_back( cmf::ToStdString( animation.name ) );
			}
		}
	}
	m_loaded = true;
	m_cmfPath = cmfPath;
	m_animationName = animationName;
	m_animation = nullptr;
	m_otherCurveNames.clear();
	if( !m_file )
	{
		return;
	}
	m_error.clear();
	for( const auto& animation : m_file->GetData().animations )
	{
		if( cmf::ToStdStringView( animation.name ) == animationName )
		{
			m_animation = &animation;
			break;
		}
	}
	if( m_animation != nullptr )
	{
		for( const auto& channel : m_animation->channels )
		{
			if( channel.targetType == cmf::AnimationChannelTargetType::Other && !channel.target.empty() && channel.curveIndex < m_animation->curves.size() && m_animation->curves[channel.curveIndex].valueDimension == 1 )
			{
				m_otherCurveNames.push_back( cmf::ToStdString( channel.target ) );
			}
		}
		std::sort( m_otherCurveNames.begin(), m_otherCurveNames.end() );
		m_otherCurveNames.erase( std::unique( m_otherCurveNames.begin(), m_otherCurveNames.end() ), m_otherCurveNames.end() );
	}
	if( animationName.empty() )
	{
		m_error = "Add an animation in the File panel";
	}
	else if( m_animation == nullptr )
	{
		m_error = "'" + cmfPath + "' has no animation '" + animationName + "'";
	}
}

void AnimationSource::Reload()
{
	m_loaded = false;
	m_file.reset();
	m_animation = nullptr;
	m_otherCurveNames.clear();
}

const std::string& AnimationSource::GetError() const
{
	return m_error;
}

const std::vector<std::string>& AnimationSource::GetAnimationNames() const
{
	return m_animationNames;
}

const cmf::Animation* AnimationSource::GetAnimation() const
{
	return m_animation;
}

float AnimationSource::GetDuration() const
{
	return m_animation != nullptr ? std::max( m_animation->duration, 0.f ) : 0.f;
}

const std::vector<std::string>& AnimationSource::GetOtherCurveNames() const
{
	return m_otherCurveNames;
}

const cmf::Skeleton* AnimationSource::GetSkeleton() const
{
	if( !m_file || m_file->GetData().skeletons.empty() )
	{
		return nullptr;
	}
	return m_file->GetData().skeletons.data();
}

void AnimationSource::Sample( float time, const cmf::Skeleton& skeleton, cmf::SkeletonPose& pose, std::vector<std::string>& blendShapeNames, std::vector<float>& blendShapeWeights ) const
{
	cmf::RestPose( pose, skeleton );
	blendShapeNames.clear();
	blendShapeWeights.clear();
	if( m_animation == nullptr )
	{
		return;
	}
	time = std::clamp( time, 0.f, GetDuration() );
	cmf::SampleAnimation( pose, *m_animation, m_animation->curves, time );
	for( const auto& channel : m_animation->channels )
	{
		if( channel.targetType != cmf::AnimationChannelTargetType::MorphTarget || channel.target.empty() || channel.curveIndex >= m_animation->curves.size() || m_animation->curves[channel.curveIndex].valueDimension != 1 )
		{
			continue;
		}
		blendShapeNames.push_back( cmf::ToStdString( channel.target ) );
		blendShapeWeights.push_back( cmf::SampleScalarCurve( m_animation->curves[channel.curveIndex], time ) );
	}
}

}
