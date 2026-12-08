#include "SampleData.h"

#include <random>
#include <string>

namespace tqapp {

void createSampleData(tq::Database& db, int customers, int orders) {
    static const char* cities[] = {"Mumbai",  "Pune",      "Delhi",  "Bengaluru", "Chennai",
                                   "Kolkata", "Hyderabad", "Jaipur", "Ahmedabad", "Lucknow"};
    static const char* first[] = {"Aarav",  "Diya",   "Ishaan", "Meera", "Kabir", "Anaya",
                                  "Vihaan", "Saanvi", "Arjun",  "Riya",  "Rohan", "Kiara"};
    static const char* last[] = {"Sharma", "Patel", "Iyer", "Khan", "Gupta", "Nair", "Reddy", "Das", "Mehta", "Singh"};
    static const char* categories[] = {"Books", "Electronics", "Kitchen", "Sports", "Toys", "Garden"};
    std::mt19937 rng(2026);
    db.executeScript(
        "CREATE TABLE customers(id INTEGER PRIMARY KEY, name TEXT NOT NULL, city TEXT, joined TEXT);"
        "CREATE TABLE products(id INTEGER PRIMARY KEY, name TEXT NOT NULL, category TEXT, price REAL);"
        "CREATE TABLE orders(id INTEGER PRIMARY KEY, customer_id INTEGER NOT NULL, product_id INTEGER NOT NULL, qty INTEGER, total REAL, "
        "status "
        "TEXT, day TEXT);");
    db.execute("BEGIN");
    for (int i = 1; i <= customers; ++i) {
        const std::string name = std::string(first[rng() % 12]) + " " + last[rng() % 10];
        const std::string day = "2025-" + std::to_string(1 + rng() % 12) + "-" + std::to_string(1 + rng() % 28);
        db.execute("INSERT INTO customers VALUES(" + std::to_string(i) + ", '" + name + "', '" + cities[rng() % 10] + "', '" + day + "')");
    }
    std::vector<double> prices;
    for (int i = 1; i <= 200; ++i) {
        const double price = static_cast<double>(99 + rng() % 9900);
        prices.push_back(price);
        db.execute("INSERT INTO products VALUES(" + std::to_string(i) + ", 'Product " + std::to_string(i) + "', '" + categories[rng() % 6] +
                   "', " + std::to_string(price) + ")");
    }
    for (int i = 1; i <= orders; ++i) {
        const int product = 1 + static_cast<int>(rng() % 200);
        const int qty = 1 + static_cast<int>(rng() % 4);
        const int customer = 1 + static_cast<int>(rng() % static_cast<unsigned>(customers));
        const char* status = rng() % 10 < 7 ? "paid" : (rng() % 2 == 0 ? "open" : "refunded");
        db.execute("INSERT INTO orders VALUES(" + std::to_string(i) + ", " + std::to_string(customer) + ", " + std::to_string(product) +
                   ", " + std::to_string(qty) + ", " + std::to_string(prices[static_cast<std::size_t>(product - 1)] * qty) + ", '" +
                   status + "', '2026-" + std::to_string(1 + rng() % 11) + "-" + std::to_string(1 + rng() % 28) + "')");
    }
    db.execute("COMMIT");
    db.executeScript(
        "CREATE INDEX orders_customer ON orders(customer_id);"
        "CREATE INDEX orders_status ON orders(status, day);"
        "CREATE INDEX customers_city ON customers(city);"
        "CREATE VIEW city_revenue AS SELECT c.city, count(*) AS orders, sum(o.total) AS revenue FROM orders o JOIN customers c ON c.id = "
        "o.customer_id WHERE o.status = 'paid' GROUP BY c.city;"
        "ANALYZE;");
}

const std::vector<std::pair<const char*, const char*>>& exampleQueries() {
    static const std::vector<std::pair<const char*, const char*>> q = {
        {"Revenue by city (join + group)",
         "SELECT c.city, count(*) AS orders, round(sum(o.total)) AS revenue\nFROM orders o JOIN customers c ON c.id = o.customer_id\nWHERE "
         "o.status = "
         "'paid'\nGROUP BY c.city\nORDER BY revenue DESC;"},
        {"One customer's orders (index lookup)",
         "SELECT o.id, p.name, o.qty, o.total, o.status\nFROM orders o JOIN products p ON p.id = o.product_id\nWHERE o.customer_id = "
         "42\nORDER BY o.id;"},
        {"Open orders in a date range (composite index)",
         "SELECT count(*), sum(total)\nFROM orders\nWHERE status = 'open' AND day BETWEEN '2026-3-1' AND '2026-6-30';"},
        {"Best product per category (correlated subquery)",
         "SELECT p.category, p.name, p.price\nFROM products p\nWHERE p.price = (SELECT max(price) FROM products q WHERE q.category = "
         "p.category)\nORDER BY p.category;"},
        {"Customers who never ordered (NOT EXISTS)",
         "SELECT count(*) FROM customers c\nWHERE NOT EXISTS (SELECT 1 FROM orders o WHERE o.customer_id = c.id);"},
        {"Top 10 customers (view + LIMIT)",
         "SELECT c.name, c.city, count(o.id) AS orders, round(sum(o.total)) AS spent\nFROM customers c LEFT JOIN orders o ON o.customer_id "
         "= "
         "c.id\nGROUP BY c.id\nORDER BY spent DESC\nLIMIT 10;"},
        {"Use the view", "SELECT * FROM city_revenue ORDER BY revenue DESC;"},
        {"Transaction demo",
         "BEGIN;\nUPDATE products SET price = price * 1.1 WHERE category = 'Books';\nSELECT category, round(avg(price), 2) FROM products "
         "GROUP BY "
         "category;\nROLLBACK;"},
    };
    return q;
}

}  // namespace tqapp
