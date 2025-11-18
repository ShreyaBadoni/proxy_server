# Proxy Server Dashboard

A real-time web dashboard for monitoring your proxy server requests.

## Features

- **Real-time Request Monitoring**: View all requests passing through the proxy server
- **Statistics Dashboard**: 
  - Total requests
  - Cache hit rate
  - Data transfer statistics
  - Success rate
  - Unique hosts
- **Advanced Filtering**:
  - Search by host, path, method, or IP address
  - Filter by errors only
  - Filter by cache hits only
- **Auto-refresh**: Automatically update every 5 seconds
- **Request Details**: View timestamp, method, host, path, client IP, status codes, sizes, and cache status

## Prerequisites

- Python 3.x (for dashboard server)
- Compiled proxy server (`proxy_server.c`)

## Setup

1. **Compile the proxy server** (if not already compiled):
   ```bash
   gcc -o proxy_server proxy_server.c -lpthread
   ```

2. **Start the proxy server**:
   ```bash
   ./proxy_server [port]
   ```
   Default port is 8888.

3. **Start the dashboard server**:
   ```bash
   python3 dashboard_server.py
   ```
   Or on Windows:
   ```bash
   python dashboard_server.py
   ```
   
   **Note**: If port 8080 is unavailable, the server will automatically try alternative ports. You can also specify a custom port:
   ```bash
   python3 dashboard_server.py 9000
   ```

4. **Open the dashboard**:
   Open your web browser and navigate to:
   ```
   http://localhost:8080
   ```

## How It Works

1. The proxy server logs all requests to `proxy_requests.json` in JSON format
2. The dashboard server reads this file and serves it via a REST API
3. The web dashboard fetches data from the API and displays it in a user-friendly interface

## Request Data

Each request log entry contains:
- **timestamp**: When the request was made
- **method**: HTTP method (GET, POST, PUT, DELETE, CONNECT)
- **host**: Target hostname
- **path**: Request path
- **client_ip**: Client IP address
- **status**: HTTP status code
- **response_size**: Size of response in bytes
- **request_size**: Size of request in bytes
- **cache_hit**: 1 if served from cache, 0 if fetched from server

## Dashboard Features

### Statistics Cards
- **Total Requests**: Number of requests processed
- **Cache Hits**: Number of cache hits and hit rate percentage
- **Total Data Transferred**: Total bytes transferred
- **Average Response Size**: Average size of responses
- **Success Rate**: Percentage of successful requests (2xx status codes)
- **Unique Hosts**: Number of unique hosts accessed

### Controls
- **Refresh**: Manually refresh the data
- **Clear Filters**: Clear all search and filter options
- **Search**: Search requests by host, path, method, or IP
- **Auto-refresh**: Automatically update every 5 seconds
- **Show errors only**: Filter to show only error responses (4xx, 5xx)
- **Cache hits only**: Filter to show only cache hits

### Request Table
The table displays all requests with:
- Color-coded HTTP methods
- Status codes with color indicators (green for success, red for errors)
- Cache hit/miss indicators
- Formatted byte sizes (B, KB, MB, GB)

## Troubleshooting

### Dashboard shows "No requests found"
- Make sure the proxy server is running
- Check that `proxy_requests.json` exists and contains data
- Verify the proxy server has handled at least one request

### Dashboard server won't start
- **Permission denied error**: Try using a port above 1024 (e.g., `python3 dashboard_server.py 9000`)
- If port 8080 is in use, the server will automatically try alternative ports
- Make sure Python 3 is installed
- Verify `dashboard.html` exists in the same directory
- On Linux/Mac, you might need to use `sudo` for ports below 1024, but it's recommended to use ports above 1024 instead

### Data not updating
- Check that the proxy server is actively logging requests
- Verify file permissions for `proxy_requests.json`
- Try manually refreshing the dashboard

## Customization

### Change Dashboard Port
You can specify a port when starting the server:
```bash
python3 dashboard_server.py 9000
```

Or edit `dashboard_server.py` and change the `DEFAULT_PORT` variable:
```python
DEFAULT_PORT = 8080  # Change to your desired port
```

### Change Log File Location
Edit both `proxy_server.c` and `dashboard_server.py`:
- In `proxy_server.c`: Change `LOG_FILE` define
- In `dashboard_server.py`: Change `LOG_FILE` variable

## Notes

- The dashboard reads from `proxy_requests.json` which is updated by the proxy server
- The log file maintains up to 1000 most recent requests (configurable in `proxy_server.c`)
- Old requests are automatically removed when the limit is reached
- The dashboard is read-only and does not modify proxy server behavior

