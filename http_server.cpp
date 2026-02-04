#include "http_server.h"
#include <cstring>
#include <sstream>
#include <iostream>
#include <fstream>
#include <algorithm>
#include <cctype>

HttpServer::HttpServer(const std::string& host, int port, DbManager* dbManager)
    : host(host), port(port), dbManager(dbManager), serverSocket(-1) {}

HttpServer::~HttpServer() {
    stop();
}

bool HttpServer::start() {
    serverSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSocket < 0) {
        std::cerr << "Failed to create socket" << std::endl;
        return false;
    }

    int opt = 1;
    if (setsockopt(serverSocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        std::cerr << "Failed to set socket options" << std::endl;
        close(serverSocket);
        return false;
    }

    struct sockaddr_in address;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);

    if (bind(serverSocket, (struct sockaddr*)&address, sizeof(address)) < 0) {
        std::cerr << "Failed to bind socket" << std::endl;
        close(serverSocket);
        return false;
    }

    if (listen(serverSocket, 10) < 0) {
        std::cerr << "Failed to listen on socket" << std::endl;
        close(serverSocket);
        return false;
    }

    std::cout << "Server started on " << host << ":" << port << std::endl;
    return true;
}

void HttpServer::run() {
    while (true) {
        struct sockaddr_in clientAddress;
        socklen_t clientAddressLen = sizeof(clientAddress);

        int clientSocket = accept(serverSocket, (struct sockaddr*)&clientAddress, &clientAddressLen);
        if (clientSocket < 0) {
            std::cerr << "Failed to accept connection" << std::endl;
            continue;
        }

        handleClient(clientSocket);
        close(clientSocket);
    }
}

void HttpServer::stop() {
    if (serverSocket >= 0) {
        close(serverSocket);
        serverSocket = -1;
    }
}

void HttpServer::handleClient(int clientSocket) {
    std::string rawRequest;
    char buffer[8192];
    int contentLength = 0;
    bool headersParsed = false;

    while (true) {
        ssize_t bytesRead = recv(clientSocket, buffer, sizeof(buffer), 0);
        if (bytesRead <= 0) {
            break;
        }

        rawRequest.append(buffer, bytesRead);

        if (!headersParsed) {
            size_t headerEnd = rawRequest.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                headersParsed = true;

                std::string headers = rawRequest.substr(0, headerEnd);
                std::transform(headers.begin(), headers.end(), headers.begin(),
                               [](unsigned char c){ return std::tolower(c); });

                size_t pos = headers.find("content-length:");
                if (pos != std::string::npos) {
                    size_t valStart = pos + 15;
                    contentLength = std::atoi(headers.c_str() + valStart);
                }
            }
        }

        if (headersParsed) {
            size_t headerEnd = rawRequest.find("\r\n\r\n");
            if (rawRequest.length() >= headerEnd + 4 + contentLength) {
                break;
            }
        }
    }

    if (rawRequest.empty()) return;

    HttpRequest httpRequest = parseRequest(rawRequest);
    HttpResponse response = handleRequest(httpRequest);

    std::string responseStr = buildResponse(response);
    send(clientSocket, responseStr.c_str(), responseStr.length(), 0);
}

HttpRequest HttpServer::parseRequest(const std::string& request) {
    HttpRequest httpRequest;
    std::istringstream stream(request);
    std::string line;

    if (std::getline(stream, line)) {
        std::istringstream lineStream(line);
        lineStream >> httpRequest.method >> httpRequest.path >> httpRequest.version;
    }

    while (std::getline(stream, line) && line != "\r") {
        size_t colonPos = line.find(':');
        if (colonPos != std::string::npos) {
            std::string key = line.substr(0, colonPos);
            std::string value = line.substr(colonPos + 2);
            if (!value.empty() && value.back() == '\r') {
                value.pop_back();
            }
            httpRequest.headers[key] = value;
        }
    }

    std::string body;
    size_t headerEndPos = request.find("\r\n\r\n");
    if (headerEndPos != std::string::npos) {
        httpRequest.body = request.substr(headerEndPos + 4);
    }

    return httpRequest;
}

std::map<std::string, std::string> HttpServer::parseJsonBody(const std::string& json) {
    std::map<std::string, std::string> result;

    size_t pos = json.find('{');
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

std::string HttpServer::mapToJson(const std::map<std::string, std::string>& data) {
    std::ostringstream json;
    json << "{";
    bool first = true;
    for (const auto& pair : data) {
        if (!first) json << ", ";
        json << "\"" << pair.first << "\": ";
        if (pair.second == "null" || pair.second.empty()) {
            json << "null";
        } else {
            json << "\"" << pair.second << "\"";
        }
        first = false;
    }
    json << "}";
    return json.str();
}

HttpResponse HttpServer::handleRequest(const HttpRequest& request) {
    HttpResponse response;
    response.version = "HTTP/1.1";
    response.headers["Access-Control-Allow-Origin"] = "*";
    response.headers["Access-Control-Allow-Methods"] = "GET, POST, PUT, DELETE, OPTIONS";
    response.headers["Access-Control-Allow-Headers"] = "Content-Type, Authorization";

    if (request.method == "OPTIONS") {
        response.statusCode = 200;
        response.statusMessage = "OK";
        response.body = "";
        return response;
    }

    if (request.path == "/" || request.path == "/index.html") {
        return serveStaticFile("index.html");
    }

    if (request.path.substr(0, 5) == "/api/") {
        response.headers["Content-Type"] = "application/json; charset=utf-8";

        std::string fullPath = request.path.substr(5);
        size_t queryPos = fullPath.find('?');
        std::string path = fullPath;
        std::string queryString = "";

        if (queryPos != std::string::npos) {
            path = fullPath.substr(0, queryPos);
            queryString = fullPath.substr(queryPos + 1);
        }

        if (path == "tables" && request.method == "GET") {
            std::string result = dbManager->getTablesList();
            response.statusCode = 200;
            response.statusMessage = "OK";
            response.body = result;
            return response;
        }

        if (path == "lookup-tables" && request.method == "GET") {
            std::string result = dbManager->getLookupTables();
            response.statusCode = 200;
            response.statusMessage = "OK";
            response.body = result;
            return response;
        }

        if (path == "queries" && request.method == "GET") {
            std::string result = dbManager->getDefaultQueries();
            response.statusCode = 200;
            response.statusMessage = "OK";
            response.body = result;
            return response;
        }

        if (path == "query/execute" && request.method == "POST") {
            std::map<std::string, std::string> data = parseJsonBody(request.body);
            std::string result = dbManager->executeCustomQuery(data["query"]);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        }

        if (path == "query/default" && request.method == "POST") {
            std::map<std::string, std::string> data = parseJsonBody(request.body);
            std::string result = dbManager->executeDefaultQuery(data["queryName"]);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        }

        if (path == "query/save" && request.method == "POST") {
            std::string result = dbManager->saveQuery(request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 201;
                response.statusMessage = "Created";
            }
            response.body = result;
            return response;
        }

        if (path == "queries/saved" && request.method == "GET") {
            std::string result = dbManager->getSavedQueries();
            response.statusCode = 200;
            response.statusMessage = "OK";
            response.body = result;
            return response;
        }

        if (path == "export" && request.method == "POST") {
            std::map<std::string, std::string> data = parseJsonBody(request.body);
            std::string format = data.count("format") ? data["format"] : "csv";
            std::string result = dbManager->exportQueryResult(data["query"], format);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        }

        if (path == "backup" && request.method == "POST") {
            std::string result = dbManager->createBackup(request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        }

        if (path == "backup/restore" && request.method == "PUT") {
            std::string result = dbManager->restoreBackup(request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        }

        if (path == "table" && request.method == "POST") {
            std::string result = dbManager->createTable(request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 201;
                response.statusMessage = "Created";
            }
            response.body = result;
            return response;
        }

        if (path == "table" && request.method == "DELETE") {
            std::string result = dbManager->dropTable(request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        }

        if (path == "auth/verify" && request.method == "POST") {
            std::map<std::string, std::string> data = parseJsonBody(request.body);
            std::string result = dbManager->verifyPassword(data["password"]);
            response.statusCode = 200;
            response.statusMessage = "OK";
            response.body = result;
            return response;
        }

        size_t slashPos = path.find('/');
        std::string mainResource = slashPos != std::string::npos ? path.substr(0, slashPos) : path;
        std::string subResource = slashPos != std::string::npos ? path.substr(slashPos + 1) : "";

        mainResource = normalizeTableName(mainResource);

        if (!subResource.empty()) {
            if (subResource == "columns") {
                if (request.method == "GET") {
                    std::string result = dbManager->getTableColumns(mainResource);
                    if (result.find("\"error\"") != std::string::npos) {
                        response.statusCode = 400;
                        response.statusMessage = "Bad Request";
                    } else {
                        response.statusCode = 200;
                        response.statusMessage = "OK";
                    }
                    response.body = result;
                    return response;
                } else if (request.method == "POST") {
                    std::map<std::string, std::string> data = parseJsonBody(request.body);
                    data["tableName"] = mainResource;
                    std::string jsonData = mapToJson(data);
                    std::string result = dbManager->addColumn(jsonData);
                    if (result.find("\"error\"") != std::string::npos) {
                        response.statusCode = 400;
                        response.statusMessage = "Bad Request";
                    } else {
                        response.statusCode = 201;
                        response.statusMessage = "Created";
                    }
                    response.body = result;
                    return response;
                } else if (request.method == "DELETE") {
                    std::map<std::string, std::string> data = parseJsonBody(request.body);
                    data["tableName"] = mainResource;
                    std::string jsonData = mapToJson(data);
                    std::string result = dbManager->dropColumn(jsonData);
                    if (result.find("\"error\"") != std::string::npos) {
                        response.statusCode = 400;
                        response.statusMessage = "Bad Request";
                    } else {
                        response.statusCode = 200;
                        response.statusMessage = "OK";
                    }
                    response.body = result;
                    return response;
                }
            }
        }

        if (request.method == "GET") {
            std::map<std::string, std::string> params = parseQueryString(queryString);
            std::string filter = params.count("filter") ? urlDecode(params["filter"]) : "";
            int limit = params.count("limit") ? std::stoi(params["limit"]) : 0;
            int offset = params.count("offset") ? std::stoi(params["offset"]) : 0;

            std::string result = dbManager->getTableData(mainResource, filter, limit, offset);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        } else if (request.method == "POST") {
            std::string result = dbManager->insertRow(mainResource, request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 201;
                response.statusMessage = "Created";
            }
            response.body = result;
            return response;
        } else if (request.method == "PUT") {
            std::string result = dbManager->updateRow(mainResource, request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        } else if (request.method == "DELETE") {
            std::string result = dbManager->deleteRow(mainResource, request.body);
            if (result.find("\"error\"") != std::string::npos) {
                response.statusCode = 400;
                response.statusMessage = "Bad Request";
            } else {
                response.statusCode = 200;
                response.statusMessage = "OK";
            }
            response.body = result;
            return response;
        } else {
            response.statusCode = 405;
            response.statusMessage = "Method Not Allowed";
            response.body = "{\"error\": \"Method not allowed\"}";
            return response;
        }
    }

    response.statusCode = 404;
    response.statusMessage = "Not Found";
    response.headers["Content-Type"] = "text/plain; charset=utf-8";
    response.body = "404 Not Found";
    return response;
}

HttpResponse HttpServer::serveStaticFile(const std::string& filename) {
    HttpResponse response;
    response.version = "HTTP/1.1";

    std::ifstream file(filename);
    if (!file.is_open()) {
        response.statusCode = 404;
        response.statusMessage = "Not Found";
        response.headers["Content-Type"] = "text/plain";
        response.body = "File not found";
        return response;
    }

    std::ostringstream content;
    content << file.rdbuf();
    file.close();

    response.statusCode = 200;
    response.statusMessage = "OK";
    response.headers["Content-Type"] = "text/html; charset=utf-8";
    response.body = content.str();

    return response;
}

std::string HttpServer::buildResponse(const HttpResponse& response) {
    std::ostringstream oss;
    oss << response.version << " " << response.statusCode << " " << response.statusMessage << "\r\n";

    for (const auto& header : response.headers) {
        oss << header.first << ": " << header.second << "\r\n";
    }

    oss << "Content-Length: " << response.body.length() << "\r\n";
    oss << "\r\n";
    oss << response.body;

    return oss.str();
}

std::string HttpServer::urlDecode(const std::string& str) {
    std::string result;
    for (size_t i = 0; i < str.length(); ++i) {
        if (str[i] == '%' && i + 2 < str.length()) {
            int value;
            std::istringstream ss(str.substr(i + 1, 2));
            ss >> std::hex >> value;
            result += static_cast<char>(value);
            i += 2;
        } else if (str[i] == '+') {
            result += ' ';
        } else {
            result += str[i];
        }
    }
    return result;
}

std::string HttpServer::normalizeTableName(const std::string& name) {
    std::string normalized = name;
    std::replace(normalized.begin(), normalized.end(), '-', '_');
    return normalized;
}

std::map<std::string, std::string> HttpServer::parseQueryString(const std::string& queryString) {
    std::map<std::string, std::string> params;
    std::istringstream stream(queryString);
    std::string pair;

    while (std::getline(stream, pair, '&')) {
        size_t eqPos = pair.find('=');
        if (eqPos != std::string::npos) {
            std::string key = pair.substr(0, eqPos);
            std::string value = pair.substr(eqPos + 1);
            params[key] = value;
        }
    }

    return params;
}
