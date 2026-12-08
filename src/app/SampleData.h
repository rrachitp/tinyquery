#pragma once

#include "core/database.h"

namespace tqapp {

// Fills an empty database with a small shop: customers, products, orders, indexes and a view.
void createSampleData(tq::Database& db, int customers = 2000, int orders = 20000);

// Example queries shown in the Query page (title, SQL).
const std::vector<std::pair<const char*, const char*>>& exampleQueries();

}  // namespace tqapp
