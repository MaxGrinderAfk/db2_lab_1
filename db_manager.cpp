#include "db_manager.h"
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <vector>

struct SavedQuery {
    int id;
    std::string name;
    std::string description;
    std::string query;
};

static std::vector<SavedQuery> ramQueries;
static int ramQueryIdCounter = 1;

DbManager::DbManager() : conn(nullptr), schemaName("libraryschema"), superPassword("123456tf") {}

DbManager::~DbManager() {
    disconnect();
}

bool DbManager::connect(const std::string& host, const std::string& dbname,
                        const std::string& user, const std::string& password) {
    std::string connStr = "host=" + host + " dbname=" + dbname +
                          " user=" + user + " password=" + password;

    conn = PQconnectdb(connStr.c_str());

    if (PQstatus(conn) != CONNECTION_OK) {
        std::cerr << "Connection failed: " << PQerrorMessage(conn) << std::endl;
        PQfinish(conn);
        conn = nullptr;
        return false;
    }

    PGresult* res = PQexec(conn, "SET client_encoding TO 'UTF8'");
    PQclear(res);

    std::string setSchemaQuery = "SET search_path TO " + schemaName;
    res = PQexec(conn, setSchemaQuery.c_str());
    PQclear(res);

    return true;
}

void DbManager::disconnect() {
    if (conn) {
        PQfinish(conn);
        conn = nullptr;
    }
}

bool DbManager::isConnected() const {
    return conn != nullptr && PQstatus(conn) == CONNECTION_OK;
}

std::string DbManager::escapeJson(const std::string& str) {
    std::string result;
    for (char c : str) {
        switch (c) {
        case '"': result += "\\\""; break;
        case '\\': result += "\\\\"; break;
        case '\b': result += "\\b"; break;
        case '\f': result += "\\f"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default:
            if ((unsigned char)c < 32) {
                char buf[7];
                snprintf(buf, sizeof(buf), "\\u%04x", c);
                result += buf;
            } else {
                result += c;
            }
        }
    }
    return result;
}

std::string DbManager::escapeSql(const std::string& str) {
    if (!conn) return str;

    char* escaped = PQescapeLiteral(conn, str.c_str(), str.length());
    if (!escaped) return "''";

    std::string result(escaped);
    PQfreemem(escaped);
    return result;
}

std::string DbManager::getTablesList() {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::string query = "SELECT table_name FROM information_schema.tables "
                        "WHERE table_schema = '" + schemaName + "' AND table_type = 'BASE TABLE' "
                                       "ORDER BY table_name";

    PGresult* res = PQexec(conn, query.c_str());

    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    int rows = PQntuples(res);
    std::ostringstream json;
    json << "{\"tables\": [";

    for (int i = 0; i < rows; ++i) {
        if (i > 0) json << ", ";
        json << "\"" << PQgetvalue(res, i, 0) << "\"";
    }

    json << "]}";
    PQclear(res);
    return json.str();
}

std::string DbManager::getLookupTables() {
    return "{\"lookupTables\": [\"publisher\", \"category\"]}";
}

std::string DbManager::getTableColumns(const std::string& tableName) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::string query =
        "SELECT "
        "    c.column_name, "
        "    c.data_type, "
        "    c.udt_name, "
        "    c.is_nullable, "
        "    c.column_default, "
        "    CASE WHEN pk.column_name IS NOT NULL THEN true ELSE false END AS is_primary, "
        "    CASE "
        "        WHEN c.column_default LIKE 'nextval%' THEN true "
        "        WHEN c.is_identity = 'YES' THEN true "
        "        ELSE false "
        "    END AS is_identity "
        "FROM information_schema.columns c "
        "LEFT JOIN ( "
        "    SELECT ku.column_name "
        "    FROM information_schema.table_constraints tc "
        "    JOIN information_schema.key_column_usage ku "
        "        ON tc.constraint_name = ku.constraint_name "
        "        AND tc.table_schema = ku.table_schema "
        "    WHERE tc.constraint_type = 'PRIMARY KEY' "
        "        AND tc.table_schema = '" + schemaName + "' "
                       "        AND tc.table_name = '" + tableName + "' "
                      ") pk ON c.column_name = pk.column_name "
                      "WHERE c.table_schema = '" + schemaName + "' AND c.table_name = '" + tableName + "' "
                                                              "ORDER BY c.ordinal_position";

    PGresult* res = PQexec(conn, query.c_str());

    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    int rows = PQntuples(res);
    std::ostringstream json;
    json << "{\"columns\": [";

    for (int i = 0; i < rows; ++i) {
        if (i > 0) json << ", ";
        json << "{";
        json << "\"name\": \"" << PQgetvalue(res, i, 0) << "\", ";

        std::string dataType = PQgetvalue(res, i, 1);
        std::string udtName = PQgetvalue(res, i, 2);
        std::string fullType = (dataType == "USER-DEFINED") ? udtName : dataType;
        if (fullType == "int8") fullType = "bigint";
        if (fullType == "int4") fullType = "integer";

        json << "\"type\": \"" << fullType << "\", ";
        json << "\"nullable\": " << (std::string(PQgetvalue(res, i, 3)) == "YES" ? "true" : "false") << ", ";
        json << "\"default\": " << (PQgetisnull(res, i, 4) ? "null" : "\"" + escapeJson(PQgetvalue(res, i, 4)) + "\"") << ", ";
        json << "\"isPrimary\": " << (std::string(PQgetvalue(res, i, 5)) == "t" ? "true" : "false") << ", ";
        json << "\"isIdentity\": " << (std::string(PQgetvalue(res, i, 6)) == "t" ? "true" : "false");
        json << "}";
    }

    json << "]}";
    PQclear(res);
    return json.str();
}

std::string DbManager::getTableData(const std::string& tableName, const std::string& filter, int limit, int offset) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::ostringstream query;
    query << "SELECT * FROM " << tableName;
    if (!filter.empty()) {
        query << " WHERE " << filter;
    }
    if (limit > 0) {
        query << " LIMIT " << limit;
    }
    if (offset > 0) {
        query << " OFFSET " << offset;
    }

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    int rows = PQntuples(res);
    int cols = PQnfields(res);

    std::ostringstream json;
    json << "{\"columns\": [";
    for (int i = 0; i < cols; ++i) {
        if (i > 0) json << ", ";
        json << "\"" << PQfname(res, i) << "\"";
    }
    json << "], \"data\": [";

    for (int i = 0; i < rows; ++i) {
        if (i > 0) json << ", ";
        json << "[";
        for (int j = 0; j < cols; ++j) {
            if (j > 0) json << ", ";
            if (PQgetisnull(res, i, j)) {
                json << "null";
            } else {
                json << "\"" << escapeJson(PQgetvalue(res, i, j)) << "\"";
            }
        }
        json << "]";
    }
    json << "]}";

    PQclear(res);
    return json.str();
}

std::string DbManager::insertRow(const std::string& tableName, const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.empty()) {
        return "{\"error\": \"No data provided\"}";
    }

    std::ostringstream query;
    query << "INSERT INTO " << tableName << " (";
    std::ostringstream values;
    values << " VALUES (";

    bool first = true;
    for (const auto& pair : data) {
        if (!first) {
            query << ", ";
            values << ", ";
        }
        query << pair.first;
        if (pair.second.empty() || pair.second == "null") {
            values << "NULL";
        } else {
            values << escapeSql(pair.second);
        }
        first = false;
    }

    query << ")";
    values << ")";
    query << values.str();

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Row inserted successfully\"}";
}

std::string DbManager::updateRow(const std::string& tableName, const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.empty()) {
        return "{\"error\": \"No data provided\"}";
    }

    std::string pkQuery = "SELECT ku.column_name "
                          "FROM information_schema.table_constraints tc "
                          "JOIN information_schema.key_column_usage ku "
                          "    ON tc.constraint_name = ku.constraint_name "
                          "    AND tc.table_schema = ku.table_schema "
                          "WHERE tc.constraint_type = 'PRIMARY KEY' "
                          "    AND tc.table_schema = '" + schemaName + "' "
                                         "    AND tc.table_name = '" + tableName + "' "
                                        "ORDER BY ku.ordinal_position "
                                        "LIMIT 1";

    PGresult* pkRes = PQexec(conn, pkQuery.c_str());
    if (PQresultStatus(pkRes) != PGRES_TUPLES_OK || PQntuples(pkRes) == 0) {
        PQclear(pkRes);
        return "{\"error\": \"Could not find primary key\"}";
    }

    std::string pkColumn = PQgetvalue(pkRes, 0, 0);
    PQclear(pkRes);

    if (data.find(pkColumn) == data.end()) {
        return "{\"error\": \"Primary key value not provided\"}";
    }

    std::string pkValue = data[pkColumn];

    std::ostringstream query;
    query << "UPDATE " << tableName << " SET ";

    bool first = true;
    for (const auto& pair : data) {
        if (pair.first == pkColumn) continue;

        if (!first) query << ", ";

        query << pair.first << " = ";
        if (pair.second.empty() || pair.second == "null") {
            query << "NULL";
        } else {
            query << escapeSql(pair.second);
        }
        first = false;
    }

    query << " WHERE " << pkColumn << " = " << escapeSql(pkValue);

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Row updated successfully\"}";
}

std::string DbManager::deleteRow(const std::string& tableName, const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.empty()) {
        return "{\"error\": \"No data provided\"}";
    }

    std::string pkQuery = "SELECT ku.column_name "
                          "FROM information_schema.table_constraints tc "
                          "JOIN information_schema.key_column_usage ku "
                          "    ON tc.constraint_name = ku.constraint_name "
                          "    AND tc.table_schema = ku.table_schema "
                          "WHERE tc.constraint_type = 'PRIMARY KEY' "
                          "    AND tc.table_schema = '" + schemaName + "' "
                                         "    AND tc.table_name = '" + tableName + "' "
                                        "ORDER BY ku.ordinal_position "
                                        "LIMIT 1";

    PGresult* pkRes = PQexec(conn, pkQuery.c_str());
    if (PQresultStatus(pkRes) != PGRES_TUPLES_OK || PQntuples(pkRes) == 0) {
        PQclear(pkRes);
        return "{\"error\": \"Could not find primary key\"}";
    }

    std::string pkColumn = PQgetvalue(pkRes, 0, 0);
    PQclear(pkRes);

    if (data.find(pkColumn) == data.end()) {
        return "{\"error\": \"Primary key value not provided\"}";
    }

    std::string pkValue = data[pkColumn];

    std::ostringstream query;
    query << "DELETE FROM " << tableName << " WHERE " << pkColumn << " = " << escapeSql(pkValue);

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Row deleted successfully\"}";
}

std::string DbManager::executeCustomQuery(const std::string& query) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    PGresult* res = PQexec(conn, query.c_str());
    ExecStatusType status = PQresultStatus(res);

    if (status != PGRES_TUPLES_OK && status != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    if (status == PGRES_TUPLES_OK) {
        int rows = PQntuples(res);
        int cols = PQnfields(res);

        std::ostringstream json;
        json << "{\"columns\": [";
        for (int i = 0; i < cols; ++i) {
            if (i > 0) json << ", ";
            json << "\"" << PQfname(res, i) << "\"";
        }
        json << "], \"data\": [";

        for (int i = 0; i < rows; ++i) {
            if (i > 0) json << ", ";
            json << "[";
            for (int j = 0; j < cols; ++j) {
                if (j > 0) json << ", ";
                if (PQgetisnull(res, i, j)) {
                    json << "null";
                } else {
                    json << "\"" << escapeJson(PQgetvalue(res, i, j)) << "\"";
                }
            }
            json << "]";
        }
        json << "]}";

        PQclear(res);
        return json.str();
    } else {
        PQclear(res);
        return "{\"success\": true, \"message\": \"Command executed successfully\"}";
    }
}

std::string DbManager::getDefaultQueries() {
    std::map<std::string, std::string> queries = getDefaultQueriesMap();

    std::ostringstream json;
    json << "{\"queries\": [";

    bool first = true;
    for (const auto& pair : queries) {
        if (!first) json << ", ";
        json << "{\"name\": \"" << escapeJson(pair.first) << "\", \"query\": \"" << escapeJson(pair.second) << "\"}";
        first = false;
    }

    json << "]}";
    return json.str();
}

std::string DbManager::executeDefaultQuery(const std::string& queryName) {
    std::map<std::string, std::string> queries = getDefaultQueriesMap();

    if (queries.find(queryName) == queries.end()) {
        return "{\"error\": \"Query not found\"}";
    }

    return executeCustomQuery(queries[queryName]);
}

std::string DbManager::exportQueryResult(const std::string& query, const std::string& format) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    PGresult* res = PQexec(conn, query.c_str());

    if (PQresultStatus(res) != PGRES_TUPLES_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    int rows = PQntuples(res);
    int cols = PQnfields(res);

    std::ostringstream result;

    if (format == "csv") {
        for (int i = 0; i < cols; ++i) {
            if (i > 0) result << ",";
            result << "\"" << PQfname(res, i) << "\"";
        }
        result << "\n";

        for (int i = 0; i < rows; ++i) {
            for (int j = 0; j < cols; ++j) {
                if (j > 0) result << ",";
                if (!PQgetisnull(res, i, j)) {
                    std::string val = PQgetvalue(res, i, j);
                    bool needsQuotes = val.find(',') != std::string::npos ||
                                       val.find('"') != std::string::npos ||
                                       val.find('\n') != std::string::npos;
                    if (needsQuotes) {
                        result << "\"";
                        for (char c : val) {
                            if (c == '"') result << "\"\"";
                            else result << c;
                        }
                        result << "\"";
                    } else {
                        result << val;
                    }
                }
            }
            result << "\n";
        }
    } else if (format == "json") {
        result << "{\"columns\": [";
        for (int i = 0; i < cols; ++i) {
            if (i > 0) result << ", ";
            result << "\"" << PQfname(res, i) << "\"";
        }
        result << "], \"data\": [";

        for (int i = 0; i < rows; ++i) {
            if (i > 0) result << ", ";
            result << "[";
            for (int j = 0; j < cols; ++j) {
                if (j > 0) result << ", ";
                if (PQgetisnull(res, i, j)) {
                    result << "null";
                } else {
                    result << "\"" << escapeJson(PQgetvalue(res, i, j)) << "\"";
                }
            }
            result << "]";
        }
        result << "]}";
    } else {
        PQclear(res);
        return "{\"error\": \"Unsupported format\"}";
    }

    PQclear(res);

    std::ostringstream json;
    json << "{\"success\": true, \"data\": \"" << escapeJson(result.str()) << "\"}";
    return json.str();
}

std::map<std::string, std::string> DbManager::getDefaultQueriesMap() {
    std::map<std::string, std::string> queries = {
        {"Все издательства", "SELECT * FROM publisher;"},
        {"Издательства основанные после 1900 года", "SELECT * FROM publisher WHERE foundation_year > 1900;"},
        {"Название, страна и город издательств", "SELECT name, country, city FROM publisher;"},
        {"Издательства отсортированные по году основания (по убыванию)", "SELECT * FROM publisher ORDER BY foundation_year DESC;"},
        {"Издательства с 'Pr' в названии", "SELECT * FROM publisher WHERE name LIKE '%Pr%';"},
        {"Издательства и их книги (INNER JOIN)", "SELECT p.name, p.country, b.title FROM publisher p INNER JOIN book b ON p.id = b.publisher_id;"},
        {"Все издательства с книгами или без (LEFT JOIN)", "SELECT p.name, p.country, b.title FROM publisher p LEFT JOIN book b ON p.id = b.publisher_id;"},
        {"Все книги и их издательства (RIGHT JOIN)", "SELECT p.name, p.country, b.title FROM publisher p RIGHT JOIN book b ON p.id = b.publisher_id;"},
        {"Все издательства и все книги (FULL OUTER JOIN)", "SELECT p.name, p.country, b.title FROM publisher p FULL OUTER JOIN book b ON p.id = b.publisher_id;"},
        {"Все категории книг", "SELECT * FROM category;"},
        {"Категории с рейтингом >= 4", "SELECT * FROM category WHERE rating >= 4;"},
        {"Название, описание и рейтинг категорий", "SELECT name, description, rating FROM category;"},
        {"Категории отсортированные по дате создания (по убыванию)", "SELECT * FROM category ORDER BY created_at DESC;"},
        {"Категории начинающиеся с 'Нау'", "SELECT * FROM category WHERE name LIKE 'Нау%';"},
        {"Категории и их книги (INNER JOIN)", "SELECT c.name, c.rating, b.title FROM category c INNER JOIN book b ON c.id = b.category_id;"},
        {"Все категории с книгами или без (LEFT JOIN)", "SELECT c.name, c.rating, b.title FROM category c LEFT JOIN book b ON c.id = b.category_id;"},
        {"Все книги и их категории (RIGHT JOIN)", "SELECT c.name, c.rating, b.title FROM category c RIGHT JOIN book b ON c.id = b.category_id;"},
        {"Все категории и все книги (FULL OUTER JOIN)", "SELECT c.name, c.rating, b.title FROM category c FULL OUTER JOIN book b ON c.id = b.category_id;"},
        {"Все книги", "SELECT * FROM book;"},
        {"Книги изданные после 2000 года с количеством страниц < 500", "SELECT * FROM book WHERE year > 2000 AND pages < 500;"},
        {"Название, ISBN, год и страницы книг", "SELECT title, isbn, year, pages FROM book;"},
        {"Книги отсортированные по году (убыв.) и страницам (возр.)", "SELECT * FROM book ORDER BY year DESC, pages ASC;"},
        {"Книги содержащие 'Д' в названии", "SELECT * FROM book WHERE title LIKE '%Д%';"},
        {"Книги и их издательства (INNER JOIN)", "SELECT b.title, b.year, p.name AS publisher_name FROM book b INNER JOIN publisher p ON b.publisher_id = p.id;"},
        {"Все книги с издательствами или без (LEFT JOIN)", "SELECT b.title, b.year, p.name AS publisher_name FROM book b LEFT JOIN publisher p ON b.publisher_id = p.id;"},
        {"Все издательства и их книги (RIGHT JOIN)", "SELECT b.title, b.year, p.name AS publisher_name FROM book b RIGHT JOIN publisher p ON b.publisher_id = p.id;"},
        {"Все книги и все издательства (FULL OUTER JOIN)", "SELECT b.title, b.year, p.name AS publisher_name FROM book b FULL OUTER JOIN publisher p ON b.publisher_id = p.id;"},
        {"Все авторы", "SELECT * FROM author;"},
        {"Авторы из Индии", "SELECT * FROM author WHERE country = 'Индия';"},
        {"ФИО, дата рождения и страна авторов", "SELECT fio, birth_date, country FROM author;"},
        {"Авторы отсортированные по дате рождения (по возрастанию)", "SELECT * FROM author ORDER BY birth_date ASC;"},
        {"Авторы с ФИО начинающимся на 'A'", "SELECT * FROM author WHERE fio LIKE 'A%';"},
        {"Все читатели", "SELECT * FROM reader;"},
        {"Читатели родившиеся после 1990-01-01", "SELECT * FROM reader WHERE birth_date > '1990-01-01';"},
        {"ФИО, телефон и email читателей", "SELECT fio, phone, email FROM reader;"},
        {"Читатели отсортированные по ФИО (по возрастанию)", "SELECT * FROM reader ORDER BY fio ASC;"},
        {"Читатели с Gmail почтой", "SELECT * FROM reader WHERE email LIKE '%@gmail.com';"},
        {"Все сотрудники", "SELECT * FROM employee;"},
        {"Сотрудники-библиотекари", "SELECT * FROM employee WHERE position = 'библиотекарь';"},
        {"ФИО, должность и дата найма сотрудников", "SELECT fio, position, hire_date FROM employee;"},
        {"Сотрудники отсортированные по дате найма (по убыванию)", "SELECT * FROM employee ORDER BY hire_date DESC;"},
        {"Сотрудники с 'ов' в ФИО", "SELECT * FROM employee WHERE fio LIKE '%ов%';"},
        {"Статистика издательств с CTE и UNION", "WITH publisher_stats AS (SELECT p.id, p.name, p.foundation_year, COUNT(b.id) AS book_count, AVG(b.pages) AS avg_pages FROM publisher p LEFT JOIN book b ON p.id = b.publisher_id GROUP BY p.id, p.name, p.foundation_year HAVING COUNT(b.id) > 2) SELECT * FROM publisher_stats WHERE id IN (SELECT id FROM publisher WHERE foundation_year > 1900) UNION SELECT id, name, foundation_year, 0, 0 FROM publisher WHERE id NOT IN (SELECT DISTINCT publisher_id FROM book WHERE publisher_id IS NOT NULL);"},
        {"Категории с книгами и подзапросами (UNION ALL)", "SELECT c.id, c.name, c.rating, COUNT(b.id) AS book_count, MAX(b.year) AS newest_book FROM category c LEFT JOIN book b ON c.id = b.category_id GROUP BY c.id, c.name, c.rating HAVING COUNT(b.id) > ANY(SELECT COUNT(*) FROM book WHERE category_id IS NOT NULL GROUP BY category_id HAVING COUNT(*) < 5) UNION ALL SELECT id, name, rating, 0, 0 FROM category WHERE description IS NOT NULL;"},
        {"Книги с одним или без авторов и ISBN (INTERSECT)", "SELECT b.id, b.title, b.year, COUNT(ba.author_id) AS author_count, MIN(b.pages) AS min_pages FROM book b LEFT JOIN book_author ba ON b.id = ba.book_id GROUP BY b.id, b.title, b.year HAVING COUNT(ba.author_id) <= 1 INTERSECT SELECT id, title, year, 0, pages FROM book WHERE isbn IS NOT NULL;"},
        {"Авторы со странами и написанными книгами (INTERSECT ALL)", "SELECT a.id, a.fio, COUNT(ba.book_id) AS books_written, SUM(b.pages) AS total_pages FROM author a LEFT JOIN book_author ba ON a.id = ba.author_id LEFT JOIN book b ON ba.book_id = b.id WHERE a.country IS NOT NULL GROUP BY a.id, a.fio HAVING COUNT(ba.book_id) > ALL(SELECT 0) INTERSECT ALL SELECT a.id, a.fio, COUNT(ba.book_id) AS books_written, SUM(b.pages) AS total_pages FROM author a LEFT JOIN book_author ba ON a.id = ba.author_id LEFT JOIN book b ON ba.book_id = b.id GROUP BY a.id, a.fio HAVING COUNT(ba.book_id) >= 1;"},
        {"Читатели взявшие книги, исключая родившихся до 1950 (EXCEPT)", "SELECT r.id, r.fio, COUNT(bi.book_id) AS books_borrowed FROM reader r LEFT JOIN book_issue bi ON r.id = bi.reader_id GROUP BY r.id, r.fio HAVING COUNT(bi.book_id) > 0 AND EXISTS (SELECT 1 FROM book_issue WHERE reader_id = r.id) EXCEPT SELECT id, fio, 0 FROM reader WHERE birth_date < '1950-01-01';"},
        {"Сотрудники выдавшие книги, исключая принятых до 2000 (EXCEPT ALL)", "SELECT e.id, e.fio, COUNT(bi.book_id) AS books_issued FROM employee e LEFT JOIN book_issue bi ON e.id = bi.employee_id GROUP BY e.id, e.fio HAVING COUNT(bi.book_id) > 0 EXCEPT ALL SELECT id, fio, 0 FROM employee WHERE hire_date < '2000-01-01';"}
    };

    return queries;
}

std::string DbManager::createBackup(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("filepath") == data.end()) {
        return "{\"error\": \"Missing filepath\"}";
    }

    std::string filepath = data["filepath"];

    std::ostringstream backup;

    backup << "-- PostgreSQL Database Backup\n";
    backup << "-- Schema: " << schemaName << "\n";
    backup << "-- Generated at: " << __DATE__ << " " << __TIME__ << "\n\n";
    backup << "SET search_path TO " << schemaName << ";\n\n";

    std::string tablesQuery = "SELECT table_name FROM information_schema.tables "
                              "WHERE table_schema = '" + schemaName + "' AND table_type = 'BASE TABLE' "
                                             "ORDER BY table_name";

    PGresult* tablesRes = PQexec(conn, tablesQuery.c_str());

    if (PQresultStatus(tablesRes) != PGRES_TUPLES_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(tablesRes);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    int tableCount = PQntuples(tablesRes);

    for (int t = 0; t < tableCount; ++t) {
        std::string tableName = PQgetvalue(tablesRes, t, 0);

        std::string createTableQuery =
            "SELECT "
            "    'CREATE TABLE ' || table_name || ' (' || "
            "    string_agg("
            "        column_name || ' ' || "
            "        CASE "
            "            WHEN data_type = 'character varying' THEN 'varchar(' || character_maximum_length || ')' "
            "            WHEN data_type = 'numeric' THEN 'numeric(' || numeric_precision || ',' || numeric_scale || ')' "
            "            WHEN data_type = 'USER-DEFINED' THEN udt_name "
            "            ELSE data_type "
            "        END || "
            "        CASE WHEN is_nullable = 'NO' THEN ' NOT NULL' ELSE '' END || "
            "        CASE WHEN column_default IS NOT NULL THEN ' DEFAULT ' || column_default ELSE '' END, "
            "        ', ' ORDER BY ordinal_position"
            "    ) || "
            "    COALESCE(', ' || ("
            "        SELECT string_agg('CONSTRAINT ' || constraint_name || ' ' || "
            "            CASE constraint_type "
            "                WHEN 'PRIMARY KEY' THEN 'PRIMARY KEY (' || ("
            "                    SELECT string_agg(column_name, ', ' ORDER BY ordinal_position) "
            "                    FROM information_schema.key_column_usage "
            "                    WHERE constraint_name = tc.constraint_name "
            "                    AND table_schema = tc.table_schema"
            "                ) || ')' "
            "                WHEN 'FOREIGN KEY' THEN 'FOREIGN KEY (' || ("
            "                    SELECT string_agg(column_name, ', ' ORDER BY ordinal_position) "
            "                    FROM information_schema.key_column_usage "
            "                    WHERE constraint_name = tc.constraint_name "
            "                    AND table_schema = tc.table_schema"
            "                ) || ') REFERENCES ' || ("
            "                    SELECT ccu.table_name || ' (' || string_agg(ccu.column_name, ', ') || ')' "
            "                    FROM information_schema.constraint_column_usage ccu "
            "                    WHERE ccu.constraint_name = tc.constraint_name "
            "                    AND ccu.table_schema = tc.table_schema"
            "                ) "
            "                WHEN 'UNIQUE' THEN 'UNIQUE (' || ("
            "                    SELECT string_agg(column_name, ', ' ORDER BY ordinal_position) "
            "                    FROM information_schema.key_column_usage "
            "                    WHERE constraint_name = tc.constraint_name "
            "                    AND table_schema = tc.table_schema"
            "                ) || ')' "
            "            END, ', ')"
            "        FROM information_schema.table_constraints tc "
            "        WHERE tc.table_name = c.table_name "
            "        AND tc.table_schema = c.table_schema"
            "    ), '') || "
            "    ');' AS create_statement "
            "FROM information_schema.columns c "
            "WHERE table_name = '" + tableName + "' "
                          "AND table_schema = '" + schemaName + "' "
                           "GROUP BY table_name";

        PGresult* createRes = PQexec(conn, createTableQuery.c_str());

        if (PQresultStatus(createRes) == PGRES_TUPLES_OK && PQntuples(createRes) > 0) {
            backup << "DROP TABLE IF EXISTS " << tableName << " CASCADE;\n";
            backup << PQgetvalue(createRes, 0, 0) << "\n\n";
        }
        PQclear(createRes);

        std::string dataQuery = "SELECT * FROM " + tableName;
        PGresult* dataRes = PQexec(conn, dataQuery.c_str());

        if (PQresultStatus(dataRes) == PGRES_TUPLES_OK) {
            int rows = PQntuples(dataRes);
            int cols = PQnfields(dataRes);

            for (int i = 0; i < rows; ++i) {
                backup << "INSERT INTO " << tableName << " (";
                for (int j = 0; j < cols; ++j) {
                    if (j > 0) backup << ", ";
                    backup << PQfname(dataRes, j);
                }
                backup << ") VALUES (";
                for (int j = 0; j < cols; ++j) {
                    if (j > 0) backup << ", ";
                    if (PQgetisnull(dataRes, i, j)) {
                        backup << "NULL";
                    } else {
                        backup << escapeSql(PQgetvalue(dataRes, i, j));
                    }
                }
                backup << ");\n";
            }
            backup << "\n";
        }

        PQclear(dataRes);
    }

    PQclear(tablesRes);

    std::ofstream file(filepath);
    if (!file.is_open()) {
        return "{\"error\": \"Failed to open file for writing\"}";
    }

    file << backup.str();
    file.close();

    return "{\"success\": true, \"message\": \"Backup created: " + filepath + "\"}";
}

std::string DbManager::restoreBackup(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("filepath") == data.end()) {
        return "{\"error\": \"Missing filepath\"}";
    }

    std::string filepath = data["filepath"];

    std::ifstream file(filepath);
    if (!file.is_open()) {
        return "{\"error\": \"Failed to open file for reading\"}";
    }

    std::ostringstream buffer;
    buffer << file.rdbuf();
    file.close();

    std::string sql = buffer.str();

    PGresult* res = PQexec(conn, "BEGIN");
    PQclear(res);

    res = PQexec(conn, sql.c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK && PQresultStatus(res) != PGRES_TUPLES_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        PQexec(conn, "ROLLBACK");
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    res = PQexec(conn, "COMMIT");
    PQclear(res);

    return "{\"success\": true, \"message\": \"Backup restored successfully\"}";
}

std::string DbManager::createTable(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("tableName") == data.end() || data.find("columns") == data.end()) {
        return "{\"error\": \"Missing required fields\"}";
    }

    std::string tableName = data["tableName"];
    std::string columns = data["columns"];

    std::ostringstream query;
    query << "CREATE TABLE " << tableName << " (" << columns << ")";

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Table created successfully\"}";
}

std::string DbManager::dropTable(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("tableName") == data.end()) {
        return "{\"error\": \"Missing tableName\"}";
    }

    std::string tableName = data["tableName"];
    std::string query = "DROP TABLE " + tableName + " CASCADE";

    PGresult* res = PQexec(conn, query.c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Table dropped successfully\"}";
}

std::string DbManager::addColumn(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("tableName") == data.end() || data.find("columnName") == data.end() ||
        data.find("columnType") == data.end()) {
        return "{\"error\": \"Missing required fields\"}";
    }

    std::string tableName = data["tableName"];
    std::string columnName = data["columnName"];
    std::string columnType = data["columnType"];

    std::ostringstream query;
    query << "ALTER TABLE " << tableName << " ADD COLUMN " << columnName << " " << columnType;

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Column added successfully\"}";
}

std::string DbManager::dropColumn(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("tableName") == data.end() || data.find("columnName") == data.end()) {
        return "{\"error\": \"Missing required fields\"}";
    }

    std::string tableName = data["tableName"];
    std::string columnName = data["columnName"];

    std::ostringstream query;
    query << "ALTER TABLE " << tableName << " DROP COLUMN " << columnName;

    PGresult* res = PQexec(conn, query.str().c_str());

    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        std::string error = PQerrorMessage(conn);
        PQclear(res);
        return "{\"error\": \"" + escapeJson(error) + "\"}";
    }

    PQclear(res);
    return "{\"success\": true, \"message\": \"Column dropped successfully\"}";
}

std::string DbManager::verifyPassword(const std::string& password) {
    if (password == superPassword) {
        return "{\"success\": true, \"role\": \"superuser\"}";
    }
    return "{\"success\": false, \"role\": \"user\"}";
}

std::map<std::string, std::string> DbManager::parseJson(const std::string& json) {
    std::map<std::string, std::string> result;
    size_t pos = 0;

    pos = json.find('{');
    if (pos == std::string::npos) return result;
    pos++;

    while (pos < json.length()) {
        while (pos < json.length() && (json[pos] == ' ' || json[pos] == '\n' || json[pos] == '\r' || json[pos] == '\t' || json[pos] == ',')) {
            pos++;
        }

        if (pos >= json.length() || json[pos] == '}') break;

        if (json[pos] != '"') {
            pos++;
            continue;
        }

        pos++;
        size_t keyStart = pos;
        while (pos < json.length() && json[pos] != '"') {
            if (json[pos] == '\\' && pos + 1 < json.length()) {
                pos += 2;
            } else {
                pos++;
            }
        }
        if (pos >= json.length()) break;

        std::string key = json.substr(keyStart, pos - keyStart);
        pos++;

        while (pos < json.length() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ':')) {
            pos++;
        }

        std::string value;
        if (json[pos] == '"') {
            pos++;
            size_t valueStart = pos;
            while (pos < json.length()) {
                if (json[pos] == '"' && (pos == valueStart || json[pos - 1] != '\\')) {
                    break;
                }
                pos++;
            }
            if (pos >= json.length()) break;

            value = json.substr(valueStart, pos - valueStart);

            std::string unescaped;
            for (size_t i = 0; i < value.length(); i++) {
                if (value[i] == '\\' && i + 1 < value.length()) {
                    if (value[i + 1] == 'n') { unescaped += '\n'; i++; }
                    else if (value[i + 1] == 'r') { unescaped += '\r'; i++; }
                    else if (value[i + 1] == 't') { unescaped += '\t'; i++; }
                    else if (value[i + 1] == '"') { unescaped += '"'; i++; }
                    else if (value[i + 1] == '\\') { unescaped += '\\'; i++; }
                    else { unescaped += value[i]; }
                } else {
                    unescaped += value[i];
                }
            }
            value = unescaped;
            pos++;
        } else if (json.substr(pos, 4) == "null") {
            value = "";
            pos += 4;
        } else if (json.substr(pos, 4) == "true") {
            value = "true";
            pos += 4;
        } else if (json.substr(pos, 5) == "false") {
            value = "false";
            pos += 5;
        } else {
            size_t valueEnd = json.find_first_of(",}", pos);
            if (valueEnd == std::string::npos) valueEnd = json.length();
            value = json.substr(pos, valueEnd - pos);

            while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\n' || value.back() == '\r')) {
                value.pop_back();
            }
            pos = valueEnd;
        }

        result[key] = value;
    }

    return result;
}

std::string DbManager::saveQuery(const std::string& jsonData) {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::map<std::string, std::string> data = parseJson(jsonData);

    if (data.find("name") == data.end() || data.find("query") == data.end()) {
        return "{\"error\": \"Missing name or query\"}";
    }

    std::string name = data["name"];
    std::string description = data.count("description") ? data["description"] : "";
    std::string queryText = data["query"];

    SavedQuery sq;
    sq.id = ramQueryIdCounter++;
    sq.name = name;
    sq.description = description;
    sq.query = queryText;

    ramQueries.push_back(sq);

    return "{\"success\": true, \"message\": \"Query saved successfully\"}";
}

std::string DbManager::getSavedQueries() {
    if (!isConnected()) {
        return "{\"error\": \"Not connected to database\"}";
    }

    std::ostringstream json;
    json << "{\"savedQueries\": [";

    for (size_t i = 0; i < ramQueries.size(); ++i) {
        if (i > 0) json << ", ";
        json << "{";
        json << "\"id\": " << ramQueries[i].id << ", ";
        json << "\"name\": \"" << escapeJson(ramQueries[i].name) << "\", ";
        json << "\"description\": \"" << escapeJson(ramQueries[i].description) << "\", ";
        json << "\"query\": \"" << escapeJson(ramQueries[i].query) << "\"";
        json << "}";
    }

    json << "]}";
    return json.str();
}
