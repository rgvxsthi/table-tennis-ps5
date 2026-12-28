/**
 * host_http.c - requests to a web server with plain sockets
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The PlayStation 5 has no libcurl. This does what the client for the online service needs
 * and no more: HTTP/1.1 without encryption, one request for each connection, an answer with a length or up to the end of
 * the connection. An address with https:// gets no answer. TT_PLAIN_HTTP builds it for the desktop, for checks.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5 || TT_PLAIN_HTTP

#include "platform/host_http.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "platform/host_log.h"
#include "platform/host_socket.h"

enum {
    kMostHead = 16 * 1024,              /* bytes before the text of an answer */
    kMostAnswer = 512 * 1024,           /* the server is not trusted: no more than this */
    kWaitTime = 100,                    /* milliseconds between two looks at m_isCancelled */
};

typedef struct Address {
    char m_name[256];                   /* for the server, with the port if the URL has one */
    char m_host[256];
    char m_port[6];
    const char* m_path;
} Address;

typedef struct Answer {
    char* m_text;                       /* ends with a zero */
    size_t m_size, m_room;
} Answer;

typedef struct Connection {
    const hostHttpRequest* m_request;
    int m_socket;
    uint64_t m_end;                     /* in milliseconds */
} Connection;

static uint64_t GetTime(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

/** Nothing in it may start a new line of the request. */
static bool IsPlainText(const char* text)
{
    for (; *text != '\0'; ++text) {
        if ((unsigned char)*text <= ' ' || *text == 0x7F) {
            return false;
        }
    }
    return true;
}

static bool SplitUrl(const char* url, Address* address)
{
    static const char kScheme[] = "http://";
    if (strncmp(url, kScheme, sizeof(kScheme) - 1) != 0 || !IsPlainText(url)) {
        return false;
    }
    url += sizeof(kScheme) - 1;
    const size_t nameLength = strcspn(url, "/");
    const size_t hostLength = strcspn(url, "/:");
    const size_t portLength = nameLength > hostLength ? nameLength - hostLength - 1 : 0;
    if (url[nameLength] != '/' || hostLength == 0 || nameLength >= sizeof(address->m_name) ||
        portLength >= sizeof(address->m_port)) {
        return false;
    }
    snprintf(address->m_name, sizeof(address->m_name), "%.*s", (int)nameLength, url);
    snprintf(address->m_host, sizeof(address->m_host), "%.*s", (int)hostLength, url);
    snprintf(address->m_port, sizeof(address->m_port), "%.*s", (int)portLength, url + hostLength + 1);
    if (portLength == 0) {
        strcpy(address->m_port, "80");
    }
    address->m_path = url + nameLength;
    return strspn(address->m_port, "0123456789") == strlen(address->m_port);
}

/** Waits a moment for the socket. False if there is no time left. The caller tries again in any case. */
static bool Wait(const Connection* connection, short events)
{
    const hostHttpRequest* const request = connection->m_request;
    if (GetTime() >= connection->m_end || (request->m_isCancelled != NULL && request->m_isCancelled(request->m_context))) {
        return false;
    }
    struct pollfd wait = {connection->m_socket, events, 0};
    if (poll(&wait, 1, kWaitTime) < 0 || (wait.revents & (POLLERR | POLLNVAL)) != 0) {
        const struct timespec pause = {0, 10 * 1000 * 1000};
        nanosleep(&pause, NULL);
    }
    return true;
}

/** The connection is perhaps not there yet: sending waits for it. */
static bool Connect(Connection* connection, const Address* address)
{
    struct in_addr number;
    struct addrinfo hints = {0};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = inet_pton(AF_INET, address->m_host, &number) == 1 ? AI_NUMERICHOST : 0;
    struct addrinfo* list = NULL;
    if (getaddrinfo(address->m_host, address->m_port, &hints, &list) != 0) {
        return false;
    }
    connection->m_socket = socket(AF_INET, SOCK_STREAM, 0);
    bool isStarted = false;
    if (connection->m_socket >= 0) {
        hostSocket_SetNonBlocking(connection->m_socket, 1);     /* if this fails, connecting takes as long as it takes */
        isStarted = connect(connection->m_socket, list->ai_addr, list->ai_addrlen) == 0 || errno == EINPROGRESS ||
                    errno == EINTR;
    }
    freeaddrinfo(list);
    return isStarted;
}

static bool SendAll(const Connection* connection, const char* text, size_t size)
{
    while (size > 0) {
        const ssize_t sent = send(connection->m_socket, text, size, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent > 0) {
            text += sent;
            size -= (size_t)sent;
        } else if ((errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOTCONN && errno != EINTR) ||
                   !Wait(connection, POLLOUT)) {
            return false;
        }
    }
    return true;
}


/** False at the end of the connection, or if something is wrong; then `*hasFailed` is set. */
static bool ReceiveSome(const Connection* connection, Answer* answer, bool* hasFailed)
{
    if (answer->m_room - answer->m_size < 2) {
        const size_t room = answer->m_room != 0 ? answer->m_room * 2 : 4096;
        char* const text = room <= kMostAnswer ? (char*)realloc(answer->m_text, room) : NULL;
        if (text == NULL) {
            *hasFailed = true;
            return false;
        }
        answer->m_text = text;
        answer->m_room = room;
    }
    for (;;) {
        const ssize_t received =
            recv(connection->m_socket, answer->m_text + answer->m_size, answer->m_room - answer->m_size - 1, MSG_DONTWAIT);
        if (received >= 0) {
            answer->m_size += (size_t)received;
            answer->m_text[answer->m_size] = '\0';
            return received > 0;
        }
        if ((errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) || !Wait(connection, POLLIN)) {
            *hasFailed = true;
            return false;
        }
    }
}

/** Reads the lines before the text, which end with a zero. `*length` is -1 if the server does not tell it. */
static int ReadHead(const char* head, long* length)
{
    static const char kLength[] = "content-length:", kEncoding[] = "transfer-encoding:";

    *length = -1;
    if (strncmp(head, "HTTP/1.", 7) != 0 || strspn(head + 7, "01") != 1 || head[8] != ' ' ||
        strspn(head + 9, "0123456789") != 3) {
        return 0;
    }
    for (const char* line = strstr(head, "\r\n"); line != NULL; line = strstr(line, "\r\n")) {
        line += 2;
        if (strncasecmp(line, kEncoding, sizeof(kEncoding) - 1) == 0) {
            HOST_NOT_IMPLEMENTED("an answer in chunks");
            return 0;
        }
        if (strncasecmp(line, kLength, sizeof(kLength) - 1) == 0) {
            const char* const number = line + sizeof(kLength) - 1 + strspn(line + sizeof(kLength) - 1, " \t");
            const size_t digits = strspn(number, "0123456789");
            if (*length >= 0 || digits == 0 || digits > 9) {
                return 0;
            }
            *length = atol(number);
        }
    }
    return atoi(head + 9);
}

/** Returns the status, or 0. Leaves only the text in `answer`. */
static int Receive(const Connection* connection, Answer* answer)
{
    bool hasFailed = false;
    char* end = NULL;
    while (end == NULL) {
        if (answer->m_size > kMostHead || !ReceiveSome(connection, answer, &hasFailed)) {
            return 0;
        }
        end = strstr(answer->m_text, "\r\n\r\n");
    }
    *end = '\0';
    const size_t start = (size_t)(end - answer->m_text) + 4;
    long length;
    const int status = ReadHead(answer->m_text, &length);
    if (status < 200) {
        return 0;
    }
    while (length < 0 || answer->m_size - start < (size_t)length) {
        if (!ReceiveSome(connection, answer, &hasFailed)) {
            if (hasFailed || length >= 0) {
                return 0;                       /* a part of an answer is none */
            }
            break;
        }
    }
    const size_t size = length >= 0 ? (size_t)length : answer->m_size - start;
    memmove(answer->m_text, answer->m_text + start, size);
    answer->m_text[size] = '\0';
    return status;
}

static bool SendRequest(const Connection* connection, const Address* address)
{
    static const char kFormat[] = "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: TableTennis\r\nConnection: close\r\n%s%s%s"
                                  "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n";
    const hostHttpRequest* const request = connection->m_request;
    const char* const token = request->m_token != NULL ? request->m_token : "";
    const char* const body = request->m_body != NULL ? request->m_body : "";
    if (!IsPlainText(token)) {
        return false;
    }
    const char* const name = token[0] != '\0' ? "Authorization: Bearer " : "";
    const char* const end = token[0] != '\0' ? "\r\n" : "";
    const size_t bodySize = strlen(body);
    const int size = snprintf(NULL, 0, kFormat, request->m_method, address->m_path, address->m_name, name, token, end, bodySize);
    char* const head = size > 0 ? (char*)malloc((size_t)size + 1) : NULL;
    if (head == NULL) {
        return false;
    }
    snprintf(head, (size_t)size + 1, kFormat, request->m_method, address->m_path, address->m_name, name, token, end, bodySize);
    const bool isSent = SendAll(connection, head, (size_t)size) && SendAll(connection, body, bodySize);
    free(head);
    return isSent;
}

int hostHttp_Send(const hostHttpRequest* request, char** body)
{
    *body = NULL;
    if (strncmp(request->m_url, "https:", 6) == 0) {
        HOST_NOT_IMPLEMENTED("https: only a server with an address that starts with http:// can be used");
        return 0;
    }
    Address address;
    if (!SplitUrl(request->m_url, &address)) {
        return 0;
    }
    Connection connection = {request, -1, GetTime() + request->m_timeoutMs};
    Answer answer = {NULL, 0, 0};
    int status = 0;
    if (Connect(&connection, &address) && SendRequest(&connection, &address)) {
        status = Receive(&connection, &answer);
    }
    if (connection.m_socket >= 0) {
        close(connection.m_socket);
    }
    if (status != 0) {
        *body = answer.m_text;
    } else {
        free(answer.m_text);
    }
    return status;
}

#endif
