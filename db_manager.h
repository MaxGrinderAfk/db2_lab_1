#ifndef DB_MANAGER_H
#define DB_MANAGER_H

#include <libpq-fe.h>
#include <string>
#include <vector>
#include <map>
#include <fstream>

class DbManager {
public:
    DbManager();
    ~DbManager();

    bool connect(const std::string& host, const std::string& dbname,
                 const std::string& user, const std::string& password);
    void disconnect();
    bool isConnected() const;

    std::string getTablesList();
    std::string getTableColumns(const std::string& tableName);
    std::string getTableData(const std::string& tableName, const std::string& filter = "", int limit = 0, int offset = 0);
    std::string insertRow(const std::string& tableName, const std::string& jsonData);
    std::string updateRow(const std::string& tableName, const std::string& jsonData);
    std::string deleteRow(const std::string& tableName, const std::string& jsonData);
    std::string executeCustomQuery(const std::string& query);
    std::string getDefaultQueries();
    std::string executeDefaultQuery(const std::string& queryName);
    std::string exportQueryResult(const std::string& query, const std::string& format);
    std::string createBackup(const std::string& jsonData);
    std::string restoreBackup(const std::string& jsonData);
    std::string createTable(const std::string& jsonData);
    std::string dropTable(const std::string& jsonData);
    std::string addColumn(const std::string& jsonData);
    std::string dropColumn(const std::string& jsonData);
    std::string verifyPassword(const std::string& password);
    std::string getLookupTables();
    std::string saveQuery(const std::string& jsonData);
    std::string getSavedQueries();

private:
    std::string escapeJson(const std::string& str);
    std::string escapeSql(const std::string& str);
    std::map<std::string, std::string> parseJson(const std::string& json);
    std::map<std::string, std::string> getDefaultQueriesMap();

    PGconn* conn;
    std::string schemaName;
    std::string superPassword;
};

#endif
