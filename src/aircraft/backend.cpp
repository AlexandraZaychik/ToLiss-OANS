#include "backend.hpp"
#include "toliss/backend.hpp"
#include "lr/backend.hpp"
#include "zibo/backend.hpp"
#include "magknight/backend.hpp"
#include "ff767/backend.hpp"
#include "falcon8x/backend.hpp"

namespace oans::aircraft {
const Backend* detect() {
    // Explicit ACF studio identity takes precedence over generic registry names.
    const Backend* backends[]={&falcon8x::backend(),&magknight::backend(),&ff767::backend(),&zibo::backend(),&lr::calibra_backend(),
                               &lr::backend(),&toliss::backend()};
    for(const auto* backend:backends)if(backend->matches())return backend;
    return nullptr;
}
}
