// Copyright © 2026 CCP ehf.

#include "uiMenubar.h"
#include <imgui.h>

#include "uiConsts.h"
#include "uiCustomWidgets.h"

void UiMenubar::Render( AppState& appState )
{
	if( ImGui::BeginMainMenuBar() )
	{
		if( ImGui::BeginMenu( "File" ) )
		{
			if( ImGui::MenuItem( "Open", "Ctrl+O" ) )
			{
				auto filePath = ImGui::OpenCmfFileDialog();
				if( filePath != nullptr )
				{
					appState.cmfLoadRequest.SetValue( filePath );
				}
			}
			if( appState.cmfContent.GetValue() == nullptr )
			{
				ImGui::BeginDisabled();
			}
			if( ImGui::MenuItem( "Load Animation Override" ) )
			{
				const auto* filePath = ImGui::OpenCmfFileDialog();
				if( filePath != nullptr )
				{
					std::shared_ptr<CmfContent> data;
					if( appState.LoadContent( filePath, data ).Succeeded() )
					{
						appState.modelState.animationOverrides.AddState( data );
					}
				}
			}
			if( appState.cmfContent.GetValue() == nullptr )
			{
				ImGui::EndDisabled();
			}

			ImGui::Separator();
			if( ImGui::MenuItem( "Exit" ) )
			{
				appState.exitRequested.SetValue( true );
			}
			ImGui::EndMenu();
		}
		auto content = appState.cmfContent.GetValue();

		if( ImGui::BeginMenu( "View" ) )
		{
			if( ImGui::BeginMenu( "Camera", content != nullptr ) )
			{
				std::vector<std::tuple<std::string, CcpMath::Sphere>> focusObjects;
				if( content != nullptr )
				{
					const auto& meshes = content->m_cmfData->meshes;

					if( meshes.size() > 1 )
					{
						focusObjects.push_back( { "Whole Model", content->GetBoundingSphere() } );
					}
					std::for_each( meshes.begin(), meshes.end(), [&focusObjects]( const cmf::Mesh& mesh ) {
						focusObjects.push_back( { cmf::ToStdString( mesh.name ), CcpMath::Sphere( mesh.bounds ) } );
					} );
				}

				uint32_t index = 0;
				for( const auto& [menuName, sphere] : focusObjects )
				{
					std::string menuLabel = "Focus on " + menuName;
					const char* shortcut = nullptr;
					if( index == 0 )
					{
						shortcut = "Ctrl+F";
					}
					if( ImGui::MenuItem( menuLabel.c_str(), shortcut ) )
					{
						appState.cameraFocus.ForceSetValue( sphere );
						appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_FOCUS );
					}
					++index;
				}
				ImGui::Separator();
				if( ImGui::MenuItem( "Look Right (+X)" ) )
				{
					appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_LOOK_RIGHT );
				}
				if( ImGui::MenuItem( "Look Left (-X)" ) )
				{
					appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_LOOK_LEFT );
				}
				if( ImGui::MenuItem( "Look Up (+Y)" ) )
				{
					appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_LOOK_UP );
				}
				if( ImGui::MenuItem( "Look Down (-Y)" ) )
				{
					appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_LOOK_DOWN );
				}
				if( ImGui::MenuItem( "Look Front (-Z)" ) )
				{
					appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_LOOK_FRONT );
				}
				if( ImGui::MenuItem( "Look Back (+Z)" ) )
				{
					appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_LOOK_BACK );
				}
				ImGui::EndMenu();
			}
			ImGui::Separator();

			RenderUiScaleMenu( appState );
			if( ImGui::MenuItem( "Reset Layout" ) )
			{
				appState.resetLayout.ForceSetValue( true );
			}

			bool uiShown = appState.showUi.GetValue();
			const char* toggleUiLabel = uiShown ? "Hide UI" : "Show UI";
			if( ImGui::MenuItem( toggleUiLabel, "Ctrl+F12" ) )
			{
				appState.showUi.SetValue( !uiShown );
			}
			ImGui::EndMenu();
		}

		ImGui::EndMainMenuBar();
	}
}

void UiMenubar::RenderUiScaleMenu( AppState& appState )
{
	if( ImGui::BeginMenu( "UI Scale" ) )
	{
		if( !m_uiScaleSliderActive )
		{
			m_uiScaleSliderValue = appState.uiScale.GetValue();
		}
		ImGui::SetNextItemWidth( UiConsts::Scaled( 160.0f ) );
		ImGui::SliderFloat( "##uiScale", &m_uiScaleSliderValue, UiConsts::MIN_UI_SCALE, UiConsts::MAX_UI_SCALE, "%.2fx", ImGuiSliderFlags_AlwaysClamp );
		m_uiScaleSliderActive = ImGui::IsItemActive();
		// rebuilding the fonts is expensive, only apply once the slider is released
		if( ImGui::IsItemDeactivatedAfterEdit() )
		{
			appState.uiScale.SetValue( m_uiScaleSliderValue );
		}
		ImGui::SameLine();
		if( ImGui::SmallButton( "Reset" ) )
		{
			appState.uiScale.SetValue( appState.defaultUiScale );
		}
		ImGui::EndMenu();
	}
	else
	{
		m_uiScaleSliderActive = false;
	}
}
