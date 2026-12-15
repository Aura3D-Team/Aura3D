#ifndef AURA_HPP
#define AURA_HPP

#include <ink/Inkogger.h>
#include <ink/ink_base.hpp>

//! The pre-release part of VERSION with its dash ("-rc.1"), empty for a release.
#ifndef AURA_VERSION_PRERELEASE
#define AURA_VERSION_PRERELEASE ""
#endif

//! VERSION as written: "1.0.0", or "1.0.0-rc.1" for a pre-release. https://semver.org
#define AURA_VERSION_STRING                                                                                            \
    INK_STR(AURA_VERSION_MAJOR) "." INK_STR(AURA_VERSION_MINOR) "." INK_STR(AURA_VERSION_PATCH) AURA_VERSION_PRERELEASE

#ifndef APPLICATION_NAME
#define APPLICATION_NAME "Aura3D"
#endif

#define ENGINE_NAME "Aura3D Engine"

#endif // AURA_HPP
