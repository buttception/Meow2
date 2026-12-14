#pragma once

/// @file
/// @brief The engine's game world and renderer (Meow2/Game) under the editor's namespace, so editor code names them
///        as it did when they were editor classes (M13: they moved into the engine for Meow2Player).

#include <Meow2/Game/GameRenderer.h>
#include <Meow2/Game/GameSession.h>
#include <Meow2/Game/GameWorld.h>

namespace Meow2::Editor
{
using Game::c_newSceneEnvironment;
using Game::GameRenderer;
using Game::GameRendererDeps;
using Game::GameRendererDesc;
using Game::GameWorld;
using Game::GameWorldDeps;
using Game::orderPickHits;
using Game::pickedBefore;
using Game::PickHit;
using Game::PickResult;
using Game::RenderStats;
using Game::selectedSpriteEntities;
using Game::spriteBounds;
using Game::tileGridOf;
using Game::underSelection;
using Game::ViewportCamera;
using Game::ViewportId;
using Game::ViewportImage;
using Game::ViewportOverlay;
} // namespace Meow2::Editor
