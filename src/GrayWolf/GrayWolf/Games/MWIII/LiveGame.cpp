#include "stdafx.h"

// Modern Warfare III (2023)'s live readers, as the common code reaches them (ICoDGame.h).

#include "GameModernWarfare6.h"
#include "Games/MWIII/MWIIIReaders.h"

namespace
{
    const MWIIIFamily::LiveGame<GameModernWarfare6> Game("MWIII", "modern_warfare_6");
    const LiveGameRegistration Registered(Game);
}
