#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include "db_manager.h"
#include <string>
#include <map>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

struct HttpRequest {
    std::string method;
    std::string path;
    std::string version;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    std::string version;
    int statusCode;
    std::string statusMessage;
    std::map<std::string, std::string> headers;
    std::string body;
};

class HttpServer {
public:
    HttpServer(const std::string& host, int port, DbManager* dbManager);
    ~HttpServer();

    bool start();
    void run();
    void stop();

private:
    void handleClient(int clientSocket);
    HttpRequest parseRequest(const std::string& request);
    HttpResponse handleRequest(const HttpRequest& request);
    HttpResponse serveStaticFile(const std::string& filename);
    std::map<std::string, std::string> parseJsonBody(const std::string& json);
    std::string mapToJson(const std::map<std::string, std::string>& data);
    std::string buildResponse(const HttpResponse& response);
    std::string urlDecode(const std::string& str);
    std::string normalizeTableName(const std::string& name);
    std::map<std::string, std::string> parseQueryString(const std::string& queryString);

    std::string host;
    int port;
    DbManager* dbManager;
    int serverSocket;
};

#endif
