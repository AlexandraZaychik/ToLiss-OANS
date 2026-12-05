#pragma once
#include "../backend.hpp"

namespace oans::ff767 {
const aircraft::Backend& backend();
bool minimum_nd_range(const aircraft::DataAccess& data,int side);
}
