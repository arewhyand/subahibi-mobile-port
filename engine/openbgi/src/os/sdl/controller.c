/* SPDX-License-Identifier: GPL-2.0-only */
#include "sdl_internal.h"

#if defined(__ANDROID__)
#include "bgi/mobile_pad.h"

static SDL_GameController* gControllers[8];

static void ConnectController(int index)
{
	if(!SDL_IsGameController(index))
		return;
	SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
	if(id < 0 || SDL_GameControllerFromInstanceID(id))
		return;
	for(size_t i = 0; i < BGI_COUNTOF(gControllers); ++i)
		if(!gControllers[i])
		{
			SDL_GameController* pad = SDL_GameControllerOpen(index);
			if(pad)
			{
				gControllers[i] = pad;
				MobilePad_Connect(id, SDL_JoystickName(SDL_GameControllerGetJoystick(pad)));
			}
			return;
		}
}

void Sdl_ControllerStart(void)
{
	if(SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
		return;
	for(int i = 0, count = SDL_NumJoysticks(); i < count; ++i)
		ConnectController(i);
}

void Sdl_ControllerStop(void)
{
	for(size_t i = 0; i < BGI_COUNTOF(gControllers); ++i)
		if(gControllers[i])
		{
			MobilePad_Disconnect(SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gControllers[i])));
			SDL_GameControllerClose(gControllers[i]);
			gControllers[i] = NULL;
		}
}

int Sdl_ControllerEvent(const SDL_Event* event)
{
	static const int8_t physical[] = {
		PAD_SOUTH, PAD_EAST, PAD_WEST, PAD_NORTH, PAD_SHARE, -1, PAD_MENU,
		PAD_L3, PAD_R3, PAD_L1, PAD_R1, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT
	};
	switch(event->type)
	{
		case SDL_CONTROLLERDEVICEADDED:
			ConnectController(event->cdevice.which);
			return 1;
		case SDL_CONTROLLERDEVICEREMOVED:
		{
			int id = event->cdevice.which;
			SDL_GameController* removed = SDL_GameControllerFromInstanceID(id);
			MobilePad_Disconnect(id);
			for(size_t i = 0; removed && i < BGI_COUNTOF(gControllers); ++i)
				if(gControllers[i] == removed)
				{
					SDL_GameControllerClose(removed);
					gControllers[i] = NULL;
					break;
				}
			return 1;
		}
		case SDL_CONTROLLERBUTTONDOWN:
		case SDL_CONTROLLERBUTTONUP:
			if(gSdlActive && event->cbutton.button < BGI_COUNTOF(physical))
				MobilePad_Button(event->cbutton.which, physical[event->cbutton.button],
					event->type == SDL_CONTROLLERBUTTONDOWN);
			return 1;
		case SDL_CONTROLLERAXISMOTION:
			if(gSdlActive)
				MobilePad_Axis(event->caxis.which, event->caxis.axis, event->caxis.value);
			return 1;
		default:
			return 0;
	}
}
#endif
