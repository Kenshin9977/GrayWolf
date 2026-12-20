#include "stdafx.h"

// Modern Warfare II (2022)'s live readers, as the common code reaches them (ICoDGame.h).

#include "GameModernWarfare5.h"
#include "Games/MWIII/MWIIIReaders.h"

namespace
{
    const MWIIIFamily::LiveGame<GameModernWarfare5> Game("IW9", "modern_warfare_5");
    const LiveGameRegistration Registered(Game);
}
