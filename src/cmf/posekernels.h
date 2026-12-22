// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf/cmf.h"
#include "cmf/transforms.h"

#include <cstddef>

// Internal pose blending kernels that operate on raw bone transform arrays. They are shared by the public
// SkeletonPose-based blending functions and by the animation network evaluation. Output arrays may alias
// any of the input arrays: every bone is read before it is written.

namespace cmf::detail
{

inline void BlendTransforms( Transform* out, const Transform* poseA, const Transform* poseB, size_t boneCount, float alpha )
{
	for( size_t i = 0; i < boneCount; ++i )
	{
		out[i] = Lerp( poseA[i], poseB[i], alpha );
	}
}

inline void BlendTransformsWeighted( Transform* out, const Transform* poseA, const Transform* poseB, const float* boneWeights, size_t boneCount, float alpha )
{
	for( size_t i = 0; i < boneCount; ++i )
	{
		out[i] = Lerp( poseA[i], poseB[i], boneWeights[i] * alpha );
	}
}

inline Transform BlendAdditiveTransform( const Transform& pose, const Transform& base, const Transform& additive, float alpha )
{
	const auto difference = Multiply( Inverse( base ), additive );
	return Multiply( pose, Lerp( Transform{}, difference, alpha ) );
}

inline void BlendAdditiveTransforms( Transform* out, const Transform* pose, const Transform* base, const Transform* additive, size_t boneCount, float alpha )
{
	for( size_t i = 0; i < boneCount; ++i )
	{
		out[i] = BlendAdditiveTransform( pose[i], base[i], additive[i], alpha );
	}
}

inline void BlendAdditiveTransformsWeighted( Transform* out, const Transform* pose, const Transform* base, const Transform* additive, const float* boneWeights, size_t boneCount, float alpha )
{
	for( size_t i = 0; i < boneCount; ++i )
	{
		out[i] = BlendAdditiveTransform( pose[i], base[i], additive[i], boneWeights[i] * alpha );
	}
}

// Model space kernels of the additive blends in the model space modes (see can::AdditiveSpace). The model space
// transform of a bone is its local transform composed with the model space transform of its parent. Rotations and
// scales are composed separately, which is exact for parents with uniform scale. Skeletons list parents before their
// children, and root bones have a parent index that is not less than their own index.

// Returns the model space transform of a bone from its local transform and the model space transform of its parent
inline Transform ToModelSpace( const Transform& local, const Transform& parentModel )
{
	return {
		XMVectorAdd( XMVector3Rotate( XMVectorMultiply( local.position, parentModel.scale ), parentModel.rotation ), parentModel.position ),
		XMQuaternionMultiply( local.rotation, parentModel.rotation ),
		XMVectorMultiply( local.scale, parentModel.scale )
	};
}

// Returns the model space transform of the parent of a bone, or the identity for root bones
inline Transform GetParentModel( const Transform* models, const uint32_t* parents, size_t bone )
{
	const size_t parent = parents[bone];
	return parent < bone ? models[parent] : Transform{};
}

// Returns the position in the space of a parent of a model space position
inline Vector3 ToParentSpace( const Vector3& position, const Transform& parentModel )
{
	return XMVectorDivide( XMVector3Rotate( XMVectorSubtract( position, parentModel.position ), XMQuaternionConjugate( parentModel.rotation ) ), parentModel.scale );
}

// Computes the model space transforms of a pose
inline void ComputeModelTransforms( Transform* out, const Transform* pose, const uint32_t* parents, size_t boneCount )
{
	for( size_t i = 0; i < boneCount; ++i )
	{
		out[i] = ToModelSpace( pose[i], GetParentModel( out, parents, i ) );
	}
}

// Prepares the base pose of a bone for ModelAdditiveDifference from its local and model space transforms: the
// position the difference is measured from (model space with modelTranslation, otherwise local), the inverse of the
// model space rotation and the inverse of the local scale
inline Transform MakeModelAdditiveBase( const Transform& local, const Transform& model, bool modelTranslation )
{
	return {
		modelTranslation ? model.position : local.position,
		XMQuaternionConjugate( model.rotation ),
		Vector3( 1.f / local.scale.x, 1.f / local.scale.y, 1.f / local.scale.z )
	};
}

// Prepares a base pose for ModelAdditiveDifference. models receives the model space transforms of the pose.
inline void MakeModelAdditiveBases( Transform* out, Transform* models, const Transform* base, const uint32_t* parents, size_t boneCount, bool modelTranslation )
{
	ComputeModelTransforms( models, base, parents, boneCount );
	for( size_t i = 0; i < boneCount; ++i )
	{
		out[i] = MakeModelAdditiveBase( base[i], models[i], modelTranslation );
	}
}

// Returns the difference of a bone of an additive pose to its base pose (see MakeModelAdditiveBase), from its local
// and model space transforms: the translation (model space with modelTranslation, otherwise local), the model space
// rotation that turns the base rotation into the additive one, and the ratio of the local scales. Differences can be
// blended with Lerp, and Lerp( Transform{}, difference, alpha ) scales one.
inline Transform ModelAdditiveDifference( const Transform& base, const Transform& local, const Transform& model, bool modelTranslation )
{
	return {
		XMVectorSubtract( modelTranslation ? model.position : local.position, base.position ),
		XMQuaternionMultiply( base.rotation, model.rotation ),
		XMVectorMultiply( local.scale, base.scale )
	};
}

// Applies a difference (see ModelAdditiveDifference) to a bone of a pose, given its local and model space transforms,
// and returns the local transform that gives the bone the resulting model space rotation (and position, with
// modelTranslation) under the model space transform of its parent in the output pose
inline Transform ApplyModelAdditive( const Transform& pose, const Transform& poseModel, const Transform& outputParentModel, const Transform& difference, bool modelTranslation )
{
	return {
		modelTranslation ? ToParentSpace( XMVectorAdd( poseModel.position, difference.position ), outputParentModel ) : Vector3( XMVectorAdd( pose.position, difference.position ) ),
		XMQuaternionMultiply( XMQuaternionMultiply( poseModel.rotation, difference.rotation ), XMQuaternionConjugate( outputParentModel.rotation ) ),
		XMVectorMultiply( pose.scale, difference.scale )
	};
}

// Applies model space differences to a pose bone by bone, in skeleton order. The difference of each bone is scaled by
// alpha and applied with ApplyModelAdditive; bone weights, if set, then blend each bone between its local transform in
// the pose and the result, so a bone with weight 0 keeps its local transform. output may alias pose: each bone is read
// before it is written. poseModels and outputModels receive the model space transforms of the pose and the output.
struct ModelAdditiveApplier
{
	const Transform* pose = nullptr;
	Transform* output = nullptr;
	Transform* poseModels = nullptr;
	Transform* outputModels = nullptr;
	const uint32_t* parents = nullptr;
	const float* boneWeights = nullptr;
	float alpha = 1.f;
	bool modelTranslation = false;

	void Apply( size_t bone, const Transform& difference ) const
	{
		const auto local = pose[bone];
		poseModels[bone] = ToModelSpace( local, GetParentModel( poseModels, parents, bone ) );
		const auto parentModel = GetParentModel( outputModels, parents, bone );
		auto result = ApplyModelAdditive( local, poseModels[bone], parentModel, Lerp( Transform{}, difference, alpha ), modelTranslation );
		if( boneWeights != nullptr )
		{
			result = Lerp( local, result, boneWeights[bone] );
		}
		output[bone] = result;
		outputModels[bone] = ToModelSpace( result, parentModel );
	}
};

// Scalar curve kernels: the scalar counterparts of the transform kernels above. Values are not clamped.

inline void BlendCurveValues( float* out, const float* poseA, const float* poseB, size_t count, float alpha )
{
	for( size_t i = 0; i < count; ++i )
	{
		out[i] = poseA[i] + ( poseB[i] - poseA[i] ) * alpha;
	}
}

inline void BlendCurveValuesWeighted( float* out, const float* poseA, const float* poseB, const float* masks, size_t count, float alpha )
{
	for( size_t i = 0; i < count; ++i )
	{
		out[i] = poseA[i] + ( poseB[i] - poseA[i] ) * masks[i] * alpha;
	}
}

inline void BlendAdditiveCurveValues( float* out, const float* pose, const float* base, const float* additive, size_t count, float alpha )
{
	for( size_t i = 0; i < count; ++i )
	{
		out[i] = pose[i] + ( additive[i] - base[i] ) * alpha;
	}
}

inline void BlendAdditiveCurveValuesWeighted( float* out, const float* pose, const float* base, const float* additive, const float* masks, size_t count, float alpha )
{
	for( size_t i = 0; i < count; ++i )
	{
		out[i] = pose[i] + ( additive[i] - base[i] ) * masks[i] * alpha;
	}
}

}
