#pragma once
#include <memory>
#include "../ui/app.h"
#include "renderer.h"

std::unique_ptr<VideoPlayer> openMacVideo(Renderer& renderer, const VideoRequest& q);
