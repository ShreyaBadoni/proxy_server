#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netdb.h>
#include <time.h>

#define MAX_BYTES 4096
#define MAX_CLIENTS 400
#define MAX_CACHE_SIZE 200*(1<<20)
#define MAX_ELEMENT_SIZE 10*(1<<20)
#define LOG_FILE "proxy_requests.json"
#define MAX_LOG_ENTRIES 1000

typedef struct cache_element {
    char* data;
    int len;
    char* url;
    time_t lru_time;
    struct cache_element* next;
} cache_element;

cache_element* head = NULL;
int cache_size = 0;
pthread_mutex_t cache_lock;
sem_t semaphore;

// ---------- Request Logging ----------

typedef struct request_log {
    char timestamp[64];
    char method[16];
    char host[256];
    char path[1024];
    char client_ip[64];
    int status;
    int response_size;
    int request_size;
    int cache_hit;
    time_t time_val;
} request_log;

request_log request_logs[MAX_LOG_ENTRIES];
int log_count = 0;
int log_index = 0;
pthread_mutex_t log_lock;

void log_request(char* method, char* host, char* path, char* client_ip, 
                 int status, int response_size, int request_size, int cache_hit) {
    pthread_mutex_lock(&log_lock);
    
    time_t now = time(NULL);
    struct tm* tm_info = localtime(&now);
    
    request_log* log = &request_logs[log_index];
    strftime(log->timestamp, sizeof(log->timestamp), "%Y-%m-%d %H:%M:%S", tm_info);
    strncpy(log->method, method, sizeof(log->method) - 1);
    strncpy(log->host, host, sizeof(log->host) - 1);
    strncpy(log->path, path, sizeof(log->path) - 1);
    strncpy(log->client_ip, client_ip, sizeof(log->client_ip) - 1);
    log->status = status;
    log->response_size = response_size;
    log->request_size = request_size;
    log->cache_hit = cache_hit;
    log->time_val = now;
    
    log_index = (log_index + 1) % MAX_LOG_ENTRIES;
    if(log_count < MAX_LOG_ENTRIES) log_count++;
    
    // Write to JSON file
    FILE* fp = fopen(LOG_FILE, "w");
    if(fp) {
        fprintf(fp, "[\n");
        int start = (log_count == MAX_LOG_ENTRIES) ? log_index : 0;
        int count = log_count;
        for(int i = 0; i < count; i++) {
            int idx = (start + i) % MAX_LOG_ENTRIES;
            request_log* entry = &request_logs[idx];
            fprintf(fp, "  {\n");
            fprintf(fp, "    \"timestamp\": \"%s\",\n", entry->timestamp);
            fprintf(fp, "    \"method\": \"%s\",\n", entry->method);
            fprintf(fp, "    \"host\": \"%s\",\n", entry->host);
            fprintf(fp, "    \"path\": \"%s\",\n", entry->path);
            fprintf(fp, "    \"client_ip\": \"%s\",\n", entry->client_ip);
            fprintf(fp, "    \"status\": %d,\n", entry->status);
            fprintf(fp, "    \"response_size\": %d,\n", entry->response_size);
            fprintf(fp, "    \"request_size\": %d,\n", entry->request_size);
            fprintf(fp, "    \"cache_hit\": %d\n", entry->cache_hit);
            fprintf(fp, "  }%s\n", (i < count - 1) ? "," : "");
        }
        fprintf(fp, "]\n");
        fclose(fp);
    }
    
    pthread_mutex_unlock(&log_lock);
}

// ---------- Cache Functions ----------

cache_element* find_in_cache(char* url) {
    pthread_mutex_lock(&cache_lock);
    cache_element* curr = head;
    while(curr) {
        if(strcmp(curr->url, url) == 0) {
            curr->lru_time = time(NULL);
            pthread_mutex_unlock(&cache_lock);
            return curr;
        }
        curr = curr->next;
    }
    pthread_mutex_unlock(&cache_lock);
    return NULL;
}

void remove_oldest_cache() {
    pthread_mutex_lock(&cache_lock);
    if(!head) { pthread_mutex_unlock(&cache_lock); return; }

    cache_element *prev = NULL, *oldest_prev = NULL;
    cache_element *curr = head;
    cache_element *oldest = head;

    while(curr) {
        if(curr->lru_time < oldest->lru_time) {
            oldest = curr;
            oldest_prev = prev;
        }
        prev = curr;
        curr = curr->next;
    }

    if(oldest_prev) {
        oldest_prev->next = oldest->next;
    } else {
        head = oldest->next;
    }

    cache_size -= oldest->len + strlen(oldest->url) + sizeof(cache_element);
    free(oldest->data);
    free(oldest->url);
    free(oldest);
    pthread_mutex_unlock(&cache_lock);
}

void add_cache_element(char* data, int size, char* url) {
    int element_size = size + strlen(url) + sizeof(cache_element);
    if(element_size > MAX_ELEMENT_SIZE) return;

    pthread_mutex_lock(&cache_lock);
    while(cache_size + element_size > MAX_CACHE_SIZE) {
        remove_oldest_cache();
    }

    cache_element* elem = (cache_element*) malloc(sizeof(cache_element));
    elem->data = (char*) malloc(size);
    memcpy(elem->data, data, size);
    elem->len = size;

    elem->url = (char*) malloc(strlen(url)+1);
    strcpy(elem->url, url);

    elem->lru_time = time(NULL);
    elem->next = head;
    head = elem;
    cache_size += element_size;
    pthread_mutex_unlock(&cache_lock);
}

// ---------- Remote Server ----------

int connect_remote(char* host, int port) {
    struct hostent* h = gethostbyname(host);
    if(!h) return -1;

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if(sock < 0) return -1;

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    memcpy(&server_addr.sin_addr, h->h_addr, h->h_length);

    if(connect(sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        close(sock);
        return -1;
    }
    return sock;
}

// ---------- Handle Request ----------

int handle_request(int clientSocket, char* host, char* path, char* client_ip, int request_size) {
    char url[2048];
    snprintf(url, sizeof(url), "%s%s", host, path);

    cache_element* cache_hit = find_in_cache(url);
    if(cache_hit) {
        printf("Cache HIT: %s\n", url);
        send(clientSocket, cache_hit->data, cache_hit->len, 0);
        log_request("GET", host, path, client_ip, 200, cache_hit->len, request_size, 1);
        return 1; // cache hit
    }

    printf("Cache MISS: %s, fetching from remote server...\n", url);

    int remoteSock = connect_remote(host, 80);
    if(remoteSock < 0) {
        printf("Failed to connect remote server %s\n", host);
        log_request("GET", host, path, client_ip, 502, 0, request_size, 0);
        return 0;
    }

    char request[MAX_BYTES];
    snprintf(request, sizeof(request),
        "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
        path, host);

    send(remoteSock, request, strlen(request), 0);

    char buffer[MAX_BYTES];
    char* full_response = malloc(1);
    int total_len = 0;
    int status_code = 200;

    // Try to extract status code from response
    int n = recv(remoteSock, buffer, MAX_BYTES, 0);
    if(n > 0) {
        if(strstr(buffer, "HTTP/1") != NULL) {
            sscanf(buffer, "HTTP/1.%*c %d", &status_code);
        }
        send(clientSocket, buffer, n, 0);
        full_response = realloc(full_response, total_len + n);
        memcpy(full_response + total_len, buffer, n);
        total_len += n;
    }

    while((n = recv(remoteSock, buffer, MAX_BYTES, 0)) > 0) {
        send(clientSocket, buffer, n, 0);

        full_response = realloc(full_response, total_len + n);
        memcpy(full_response + total_len, buffer, n);
        total_len += n;
    }

    add_cache_element(full_response, total_len, url);
    log_request("GET", host, path, client_ip, status_code, total_len, request_size, 0);
    free(full_response);
    close(remoteSock);
    return 0; // fetched from server
}
int handle_other_methods(int clientSocket, char* host, char* path, char* raw_request, int bytes, char* method, char* client_ip) {
    int remoteSock = connect_remote(host, 80);
    if(remoteSock < 0) {
        printf("Failed to connect remote server %s\n", host);
        log_request(method, host, path, client_ip, 502, 0, bytes, 0);
        return 0;
    }

    // Forward the exact request received from client (including body)
    send(remoteSock, raw_request, bytes, 0);

    char buffer[MAX_BYTES];
    int total_response = 0;
    int status_code = 200;
    
    int n = recv(remoteSock, buffer, MAX_BYTES, 0);
    if(n > 0) {
        if(strstr(buffer, "HTTP/1") != NULL) {
            sscanf(buffer, "HTTP/1.%*c %d", &status_code);
        }
        send(clientSocket, buffer, n, 0);
        total_response += n;
    }
    
    while((n = recv(remoteSock, buffer, MAX_BYTES, 0)) > 0) {
        send(clientSocket, buffer, n, 0);
        total_response += n;
    }

    log_request(method, host, path, client_ip, status_code, total_response, bytes, 0);
    close(remoteSock);
    return 1;
}
int handle_connect(int clientSock, char* host, int port, char* client_ip) {
    int remoteSock = connect_remote(host, port);
    if(remoteSock < 0) {
        log_request("CONNECT", host, "", client_ip, 502, 0, 0, 0);
        return 0;
    }

    // Tell browser the tunnel is ready
    char ok[] = "HTTP/1.1 200 Connection Established\r\n\r\n";
    send(clientSock, ok, strlen(ok), 0);

    // Now tunnel data both ways
    fd_set fds;
    char buf[MAX_BYTES];
    int n;
    int total_bytes = 0;

    while (1) {
        FD_ZERO(&fds);
        FD_SET(clientSock, &fds);
        FD_SET(remoteSock, &fds);

        int maxfd = (clientSock > remoteSock ? clientSock : remoteSock) + 1;

        if (select(maxfd, &fds, NULL, NULL, NULL) < 0) break;

        // From client → server
        if (FD_ISSET(clientSock, &fds)) {
            n = recv(clientSock, buf, sizeof(buf), 0);
            if (n <= 0) break;
            send(remoteSock, buf, n, 0);
            total_bytes += n;
        }

        // From server → client
        if (FD_ISSET(remoteSock, &fds)) {
            n = recv(remoteSock, buf, sizeof(buf), 0);
            if (n <= 0) break;
            send(clientSock, buf, n, 0);
            total_bytes += n;
        }
    }

    char path[256];
    snprintf(path, sizeof(path), "%s:%d", host, port);
    log_request("CONNECT", host, path, client_ip, 200, total_bytes, 0, 0);
    close(remoteSock);
    return 1;
}

// ---------- Thread Function ----------

void* thread_fn(void* arg) {
    sem_wait(&semaphore);
    int clientSocket = *(int*)arg;

    // Get client IP address
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);
    getpeername(clientSocket, (struct sockaddr*)&client_addr, &addr_len);
    char client_ip[64];
    strncpy(client_ip, inet_ntoa(client_addr.sin_addr), sizeof(client_ip) - 1);

    char buffer[MAX_BYTES];
    bzero(buffer, MAX_BYTES);

    int bytes_received = recv(clientSocket, buffer, MAX_BYTES, 0);
    if (bytes_received <= 0) {
        close(clientSocket);
        sem_post(&semaphore);
        return NULL;
    }

    /* -------- FIX FOR POST/PUT/DELETE -------- */

    int total = bytes_received;

    // Find end of headers
    char *header_end = strstr(buffer, "\r\n\r\n");
    int header_len = header_end ? (header_end - buffer + 4) : bytes_received;

    int content_len = 0;

    // Extract content length
    char *cl_ptr = strcasestr(buffer, "Content-Length:");
    if (cl_ptr) {
        sscanf(cl_ptr, "Content-Length: %d", &content_len);
    }

    int body_received = total - header_len;

    // Read full body
    while (body_received < content_len) {
        int n = recv(clientSocket, buffer + total, MAX_BYTES - total, 0);
        if (n <= 0) break;
        total += n;
        body_received += n;
    }

    bytes_received = total;   // <---- FIXED
    /* ------------------------------------------ */

    printf("\n--- New Client Request ---\n%s\n", buffer);
    fflush(stdout);

    char method[10], path[1024], host[1024];
    sscanf(buffer, "%s %s", method, path);

    char* host_ptr = strstr(buffer, "Host: ");
    if(host_ptr) sscanf(host_ptr, "Host: %s", host);

    printf("Parsed Request -> Method: %s, Host: %s, Path: %s\n",
           method, host, path);
    fflush(stdout);
    
    if(strcmp(method, "CONNECT") == 0) {
        char connect_host[256];
        int connect_port;

        // CONNECT host:port
        sscanf(path, "%[^:]:%d", connect_host, &connect_port);

        printf("HTTPS Request (CONNECT) → Host: %s, Port: %d\n", connect_host, connect_port);

        handle_connect(clientSocket, connect_host, connect_port, client_ip);
    }
    else if(strcmp(method, "GET") == 0) {
        handle_request(clientSocket, host, path, client_ip, bytes_received);
    }
    else if(strcmp(method, "POST") == 0 ||
            strcmp(method, "PUT") == 0 ||
            strcmp(method, "DELETE") == 0) {

        printf("Forwarding %s request to server...\n", method);
        handle_other_methods(clientSocket, host, path, buffer, bytes_received, method, client_ip);
    }
    else {
        char error_msg[] = "HTTP/1.1 501 Not Implemented\r\nContent-Length: 0\r\n\r\n";
        send(clientSocket, error_msg, strlen(error_msg), 0);
        log_request(method, host, path, client_ip, 501, 0, bytes_received, 0);
    }

    shutdown(clientSocket, SHUT_RDWR);
    close(clientSocket);
    sem_post(&semaphore);
    return NULL;
}


// ---------- Main ----------

int main(int argc, char* argv[]) {
    int port = 8888;
    if(argc == 2) port = atoi(argv[1]);

    pthread_mutex_init(&cache_lock, NULL);
    pthread_mutex_init(&log_lock, NULL);
    sem_init(&semaphore, 0, MAX_CLIENTS);
    
    // Initialize log file
    FILE* fp = fopen(LOG_FILE, "w");
    if(fp) {
        fprintf(fp, "[]\n");
        fclose(fp);
    }

    int serverSock = socket(AF_INET, SOCK_STREAM, 0);
    if(serverSock < 0) { perror("socket"); exit(1); }

    int reuse = 1;
    setsockopt(serverSock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = INADDR_ANY;

    if(bind(serverSock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind");
        exit(1);
    }

    listen(serverSock, MAX_CLIENTS);
    printf("Starting proxy server at port %d\n", port);

    pthread_t tid[MAX_CLIENTS];
    int i = 0;
    while(1) {
        struct sockaddr_in client_addr;
        socklen_t len = sizeof(client_addr);
        int clientSock = accept(serverSock, (struct sockaddr*)&client_addr, &len);
        if(clientSock < 0) continue;

        pthread_create(&tid[i++], NULL, thread_fn, &clientSock);
        if(i >= MAX_CLIENTS) i = 0; // wrap around
    }

    close(serverSock);
    return 0;
}
