// Copyright © 2026 CCP ehf.

#pragma once

#include "assetLoader.h"

#include <cmf/animation.h>

#include <memory>
#include <string>
#include <vector>

namespace animmarkup
{

/** The animation the markers belong to: the CMF file of a CAM file and the animation in it. */
class AnimationSource
{
public:
	/** Loads the CMF file and finds the animation, unless the same file and animation are loaded already. A file that
	* failed to load is read again only after Reload. */
	void Update( const editorcommon::FileAssetLoader& loader, const std::string& cmfPath, const std::string& animationName );
	/** Forgets the loaded file, so that the next Update reads it again. */
	void Reload();

	/** Returns a description of why the animation can't be played, or an empty string if it can. */
	[[nodiscard]] const std::string& GetError() const;
	/** Names of the animations in the CMF file, in file order. */
	[[nodiscard]] const std::vector<std::string>& GetAnimationNames() const;
	/** The animation, or nullptr if it is missing. */
	[[nodiscard]] const cmf::Animation* GetAnimation() const;
	/** Duration of the animation in seconds, or 0 without animation. */
	[[nodiscard]] float GetDuration() const;
	/** Names of the scalar curves of type Other the animation animates, sorted; empty without animation. Curves of the
	* CAM file with these names replace them in animation networks. */
	[[nodiscard]] const std::vector<std::string>& GetOtherCurveNames() const;
	/** The first skeleton of the CMF file, or nullptr if it has none. */
	[[nodiscard]] const cmf::Skeleton* GetSkeleton() const;

	/** Poses a skeleton with the animation at a time, clamped to the animation: the rest pose with the animated bones,
	* bound by name. Sets the names and weights of the morph targets the animation animates. Without animation, the
	* pose is the rest pose and there are no weights. */
	void Sample( float time, const cmf::Skeleton& skeleton, cmf::SkeletonPose& pose, std::vector<std::string>& blendShapeNames, std::vector<float>& blendShapeWeights ) const;

private:
	std::string m_cmfPath;
	std::string m_animationName;
	bool m_loaded = false;
	std::shared_ptr<const editorcommon::CmfFile> m_file;
	const cmf::Animation* m_animation = nullptr;
	std::vector<std::string> m_animationNames;
	std::vector<std::string> m_otherCurveNames;
	std::string m_error;
};

}
