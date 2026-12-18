/* DO NOT USE - intentionally empty.
 *
 * libc++'s __configuration/platform.h does `#include <features.h>` while it
 * is still defining its own macros. A project header with this name on the
 * -I path therefore hijacks the standard library's own header and every
 * translation unit dies inside libc++ internals.
 *
 * The module's real declarations live in df_features.h.
 */
