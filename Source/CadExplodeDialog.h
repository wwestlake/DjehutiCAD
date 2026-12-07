#pragma once

#include <JuceHeader.h>
#include "CadDocument.h"
#include "CadMotionRuntime.h"

// Exploded View window (View menu). Every button runs the same cad_explode operation an agent uses.
void showCadExplodeDialog(std::shared_ptr<djehuti::cad::CadCommandService> service, std::shared_ptr<djehuti::cad::CadMotionRuntime> runtime);
