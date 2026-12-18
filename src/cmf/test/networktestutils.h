// Copyright © 2026 CCP ehf.

#pragma once

#include "gtest/gtest.h"

#include "cmf/animationmarkers.h"
#include "cmf/animationnetworkbuilder.h"
#include "cmf/memallocator.h"
#include "cmf/writer.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace networktest
{

constexpr uint32_t ROOT_BONE = 0;
constexpr uint32_t CHILD_BONE = 1;
constexpr uint32_t LEAF_BONE = 2;
constexpr uint32_t BONE_COUNT = 3;
constexpr uint32_t NO_PARENT = 0xffffffff;

constexpr const char* SKELETON_NAME = "Skeleton";
constexpr const char* MASK_NAME = "Upper";
constexpr const char* MOVE_ANIMATION = "Move";
constexpr const char* LIFT_ANIMATION = "Lift";
constexpr const char* SLOW_ANIMATION = "Slow";

/** Weight of the Child bone in the bone mask; the Leaf bone has weight 1. */
constexpr float CHILD_MASK_WEIGHT = 0.5f;

/** Animation length of the Move and Lift animations. */
constexpr float ANIMATION_DURATION = 2.f;

/** Animation length of the Slow animation. */
constexpr float SLOW_DURATION = 4.f;

/** Position of the Child bone in the Move animation at the given local time: (time, 0, 0). */
inline Vector3 MovePosition( float time )
{
	return { time, 0.f, 0.f };
}

/** Position of the Leaf bone in the Lift animation at the given local time: (0, time * 10, 0). */
inline Vector3 LiftPosition( float time )
{
	return { 0.f, time * 10.f, 0.f }; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): documented in the comment above
}

/** Position of the Root bone in the Slow animation at the given local time: (0, 0, time). */
inline Vector3 SlowPosition( float time )
{
	return { 0.f, 0.f, time };
}

/** In-memory CMF data with a three bone skeleton (Root -> Child -> Leaf), a bone mask and three animations: Move,
* Lift and Slow, which is longer than the others. */
struct TestAsset
{
	cmf::MemoryAllocator allocator;
	cmf::Data data;

	TestAsset()
	{
		cmf::Skeleton skeleton;
		skeleton.name = allocator.AllocateString( SKELETON_NAME );
		const std::vector<std::pair<const char*, uint32_t>> bones = { { "Root", NO_PARENT }, { "Child", ROOT_BONE }, { "Leaf", CHILD_BONE } };
		for( const auto& [name, parent] : bones )
		{
			cmf::Modify( skeleton.bones, allocator ).push_back( allocator.AllocateString( name ) );
			cmf::Modify( skeleton.parents, allocator ).push_back( parent );
			cmf::Modify( skeleton.restTransforms, allocator ).push_back( cmf::Transform{} );
			cmf::Modify( skeleton.invBindTransforms, allocator ).push_back( Matrix{} );
		}
		cmf::BoneMask mask;
		mask.name = allocator.AllocateString( MASK_NAME );
		cmf::Modify( mask.weights, allocator ) = std::vector<cmf::BoneWeight>{ { CHILD_BONE, CHILD_MASK_WEIGHT }, { LEAF_BONE, 1.f } };
		cmf::Modify( skeleton.boneMasks, allocator ).push_back( mask );
		cmf::Modify( data.skeletons, allocator ).push_back( skeleton );

		cmf::Modify( data.animations, allocator ).push_back( MakeAnimation( MOVE_ANIMATION, "Child", MovePosition( 0.f ), MovePosition( ANIMATION_DURATION ) ) );
		cmf::Modify( data.animations, allocator ).push_back( MakeAnimation( LIFT_ANIMATION, "Leaf", LiftPosition( 0.f ), LiftPosition( ANIMATION_DURATION ) ) );
		cmf::Modify( data.animations, allocator ).push_back( MakeAnimation( SLOW_ANIMATION, "Root", SlowPosition( 0.f ), SlowPosition( SLOW_DURATION ), SLOW_DURATION ) );
	}

	TestAsset( const TestAsset& ) = delete;
	TestAsset( TestAsset&& ) = delete;
	TestAsset& operator=( const TestAsset& ) = delete;
	TestAsset& operator=( TestAsset&& ) = delete;
	~TestAsset() = default;

	/** Returns the asset serialized as a CMF file. */
	[[nodiscard]] std::vector<uint8_t> BuildCmfFile() const
	{
		cmf::MemoryAllocator bufferAllocator;
		const cmf::BufferManager buffers( bufferAllocator );
		return cmf::BuildFile( data, buffers );
	}

private:
	cmf::Animation MakeAnimation( const char* name, const char* bone, const Vector3& start, const Vector3& end, float duration = ANIMATION_DURATION )
	{
		const std::vector<float> knots = { 0.f, duration };
		const std::vector<Vector3> values = { start, end };

		cmf::AnimationCurve curve;
		curve.valueDimension = 3;
		curve.interpolation = cmf::Interpolation::Linear;
		curve.knotType = cmf::ElementType::Float32;
		curve.valueType = cmf::ElementType::Float32;
		curve.knotCount = static_cast<uint32_t>( knots.size() );
		curve.knots = allocator.AllocateSpan<uint8_t>( knots.size() * sizeof( float ) );
		std::memcpy( curve.knots.data(), knots.data(), knots.size() * sizeof( float ) );
		curve.values = allocator.AllocateSpan<uint8_t>( values.size() * sizeof( Vector3 ) );
		std::memcpy( curve.values.data(), values.data(), values.size() * sizeof( Vector3 ) );

		cmf::AnimationChannel channel;
		channel.target = allocator.AllocateString( bone );
		channel.targetType = cmf::AnimationChannelTargetType::BonePosition;
		channel.curveIndex = 0;

		cmf::Animation animation;
		animation.name = allocator.AllocateString( name );
		animation.duration = duration;
		cmf::Modify( animation.channels, allocator ).push_back( channel );
		cmf::Modify( animation.curves, allocator ).push_back( curve );
		return animation;
	}
};

/** Asset loader that serves registered assets, either immediately or when Complete is called. */
class FakeLoader : public cmf::AnimationAssetLoader
{
public:
	/** When true, callbacks are deferred until Complete is called. */
	void SetDeferred( bool deferred )
	{
		m_deferred = deferred;
	}

	/** Paths passed to RequestLoadCmf, in call order. */
	[[nodiscard]] const std::vector<std::string>& GetRequests() const
	{
		return m_requests;
	}

	/** Paths passed to ReleaseCmf, in call order. */
	[[nodiscard]] const std::vector<std::string>& GetReleases() const
	{
		return m_releases;
	}

	void AddAsset( const std::string& path, const cmf::Data* data )
	{
		m_assets[path] = data;
	}

	void RequestLoadCmf( std::string_view path, CmfCallback onLoaded ) override
	{
		m_requests.emplace_back( path );
		if( m_deferred )
		{
			m_pending.emplace_back( std::string( path ), std::move( onLoaded ) );
		}
		else
		{
			onLoaded( Find( path ) );
		}
	}

	void ReleaseCmf( std::string_view path ) override
	{
		m_releases.emplace_back( path );
	}

	/** Registers the contents of a CAN file. */
	void AddNetwork( const std::string& path, std::vector<uint8_t> file )
	{
		m_networks[path] = std::move( file );
	}

	void RequestLoadNetwork( std::string_view path, NetworkCallback onLoaded ) override
	{
		m_networkRequests.emplace_back( path );
		if( m_deferred )
		{
			m_pendingNetworks.emplace_back( std::string( path ), std::move( onLoaded ) );
		}
		else
		{
			CallNetworkCallback( path, onLoaded );
		}
	}

	void ReleaseNetwork( std::string_view path ) override
	{
		m_networkReleases.emplace_back( path );
	}

	/** Paths passed to RequestLoadNetwork, in call order. */
	[[nodiscard]] const std::vector<std::string>& GetNetworkRequests() const
	{
		return m_networkRequests;
	}

	/** Registers the contents of a CAM file. */
	void AddCam( const std::string& path, std::vector<uint8_t> file )
	{
		m_cams[path] = std::move( file );
	}

	void RequestLoadCam( std::string_view path, CamCallback onLoaded ) override
	{
		m_camRequests.emplace_back( path );
		if( m_deferred )
		{
			m_pendingCams.emplace_back( std::string( path ), std::move( onLoaded ) );
		}
		else
		{
			CallCamCallback( path, onLoaded );
		}
	}

	void ReleaseCam( std::string_view path ) override
	{
		m_camReleases.emplace_back( path );
	}

	/** Returns the registered CAM file at a path, the same data loads of the path get, or nullptr. */
	[[nodiscard]] const cmf::cam::MarkerFile* GetCamFile( const std::string& path ) const
	{
		auto it = m_cams.find( path );
		return it == m_cams.end() ? nullptr : &cmf::cam::GetMarkerFile( it->second.data() );
	}

	/** Paths passed to RequestLoadCam, in call order. */
	[[nodiscard]] const std::vector<std::string>& GetCamRequests() const
	{
		return m_camRequests;
	}

	/** Returns the number of times a CAM file was requested minus the number of times it was released. */
	[[nodiscard]] int64_t GetCamReferenceBalance( const std::string& path ) const
	{
		return std::count( m_camRequests.begin(), m_camRequests.end(), path ) - std::count( m_camReleases.begin(), m_camReleases.end(), path );
	}

	/** Completes all deferred requests. */
	void Complete()
	{
		auto pending = std::move( m_pending );
		m_pending.clear();
		for( auto& [path, callback] : pending )
		{
			callback( Find( path ) );
		}
		auto pendingNetworks = std::move( m_pendingNetworks );
		m_pendingNetworks.clear();
		for( auto& [path, callback] : pendingNetworks )
		{
			CallNetworkCallback( path, callback );
		}
		auto pendingCams = std::move( m_pendingCams );
		m_pendingCams.clear();
		for( auto& [path, callback] : pendingCams )
		{
			CallCamCallback( path, callback );
		}
	}

	/** Returns the number of times a path was requested minus the number of times it was released. */
	[[nodiscard]] int64_t GetReferenceBalance( const std::string& path ) const
	{
		return std::count( m_requests.begin(), m_requests.end(), path ) - std::count( m_releases.begin(), m_releases.end(), path );
	}

	/** Returns the number of times a CAN file was requested minus the number of times it was released. */
	[[nodiscard]] int64_t GetNetworkReferenceBalance( const std::string& path ) const
	{
		return std::count( m_networkRequests.begin(), m_networkRequests.end(), path ) - std::count( m_networkReleases.begin(), m_networkReleases.end(), path );
	}

private:
	[[nodiscard]] const cmf::Data* Find( std::string_view path ) const
	{
		auto it = m_assets.find( std::string( path ) );
		return it == m_assets.end() ? nullptr : it->second;
	}

	void CallNetworkCallback( std::string_view path, const NetworkCallback& callback ) const
	{
		// Like real loaders, files are validated before their networks are passed on
		auto it = m_networks.find( std::string( path ) );
		if( it == m_networks.end() || !cmf::can::ValidateFile( it->second.data(), it->second.size() ) )
		{
			callback( nullptr );
		}
		else
		{
			callback( &cmf::can::GetNetworks( it->second.data() ) );
		}
	}

	void CallCamCallback( std::string_view path, const CamCallback& callback ) const
	{
		auto it = m_cams.find( std::string( path ) );
		if( it == m_cams.end() || !cmf::cam::ValidateFile( it->second.data(), it->second.size() ) )
		{
			callback( nullptr );
		}
		else
		{
			callback( &cmf::cam::GetMarkerFile( it->second.data() ) );
		}
	}

	bool m_deferred = false;
	std::vector<std::string> m_camRequests;
	std::vector<std::string> m_camReleases;
	std::map<std::string, std::vector<uint8_t>> m_cams;
	std::vector<std::pair<std::string, CamCallback>> m_pendingCams;
	std::vector<std::string> m_requests;
	std::vector<std::string> m_releases;
	std::vector<std::string> m_networkRequests;
	std::vector<std::string> m_networkReleases;
	std::map<std::string, const cmf::Data*> m_assets;
	std::map<std::string, std::vector<uint8_t>> m_networks;
	std::vector<std::pair<std::string, CmfCallback>> m_pending;
	std::vector<std::pair<std::string, NetworkCallback>> m_pendingNetworks;
};

constexpr const char* ASSET_PATH = "assets/character.cmf";

/** Saves a network in the CAN format, failing the test if saving fails. */
inline std::vector<uint8_t> SaveNetwork( const cmf::AnimationNetworkBuilder& network )
{
	std::vector<uint8_t> file;
	const auto result = network.Save( file );
	EXPECT_TRUE( result ) << result.error;
	return file;
}

/** Sets up a network whose skeleton comes from ASSET_PATH and whose root graph has an Output node. */
inline cmf::AnimationNodeId SetUpNetwork( cmf::AnimationNetworkBuilder& network )
{
	network.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	return network.GetRootGraph().AddNode( cmf::AnimationNodeType::Output );
}

}
