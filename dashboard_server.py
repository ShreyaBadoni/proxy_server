#!/usr/bin/env python3
"""
Dashboard server for proxy server monitoring.
Serves the dashboard HTML and provides API endpoint for request data.
"""

import http.server
import socketserver
import json
import os
import sys
import socket
import urllib.parse
from pathlib import Path

DEFAULT_PORT = 8080
LOG_FILE = "proxy_requests.json"

class ReusableTCPServer(socketserver.TCPServer):
    """TCP Server with socket reuse option to avoid 'Address already in use' errors"""
    allow_reuse_address = True

class DashboardHandler(http.server.SimpleHTTPRequestHandler):
    def do_GET(self):
        parsed_path = urllib.parse.urlparse(self.path)
        
        if parsed_path.path == '/api/requests':
            self.serve_api()
        elif parsed_path.path == '/' or parsed_path.path == '/dashboard.html':
            self.serve_dashboard()
        else:
            super().do_GET()
    
    def serve_api(self):
        """Serve request data as JSON"""
        try:
            if os.path.exists(LOG_FILE):
                with open(LOG_FILE, 'r') as f:
                    data = json.load(f)
                # Reverse to show newest first
                data.reverse()
            else:
                data = []
            
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
            self.wfile.write(json.dumps(data).encode())
        except Exception as e:
            self.send_response(500)
            self.send_header('Content-Type', 'application/json')
            self.end_headers()
            self.wfile.write(json.dumps({'error': str(e)}).encode())
    
    def serve_dashboard(self):
        """Serve the dashboard HTML file"""
        try:
            with open('dashboard.html', 'rb') as f:
                content = f.read()
            
            self.send_response(200)
            self.send_header('Content-Type', 'text/html')
            self.end_headers()
            self.wfile.write(content)
        except FileNotFoundError:
            self.send_response(404)
            self.send_header('Content-Type', 'text/plain')
            self.end_headers()
            self.wfile.write(b'Dashboard file not found')
        except Exception as e:
            self.send_response(500)
            self.send_header('Content-Type', 'text/plain')
            self.end_headers()
            self.wfile.write(f'Error: {str(e)}'.encode())
    
    def log_message(self, format, *args):
        """Override to reduce log noise"""
        pass

def is_port_available(port):
    """Check if a port is available"""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        try:
            s.bind(('', port))
            return True
        except OSError:
            return False

def find_available_port(start_port, max_attempts=10):
    """Find an available port starting from start_port"""
    for i in range(max_attempts):
        port = start_port + i
        if is_port_available(port):
            return port
    return None

def main():
    # Parse command line arguments
    port = DEFAULT_PORT
    if len(sys.argv) > 1:
        try:
            port = int(sys.argv[1])
            if port < 1 or port > 65535:
                print(f"Error: Port must be between 1 and 65535")
                sys.exit(1)
        except ValueError:
            print(f"Error: Invalid port number '{sys.argv[1]}'")
            print(f"Usage: {sys.argv[0]} [port]")
            sys.exit(1)
    
    # Check if port is available, try alternatives if not
    if not is_port_available(port):
        print(f"Warning: Port {port} is not available.")
        print(f"Trying to find an alternative port...")
        alt_port = find_available_port(port + 1)
        if alt_port:
            port = alt_port
            print(f"Using port {port} instead.")
        else:
            print(f"Error: Could not find an available port.")
            print(f"Please specify a different port or free up port {DEFAULT_PORT}.")
            sys.exit(1)
    
    print(f"Starting dashboard server on port {port}")
    print(f"Open http://localhost:{port} in your browser")
    print(f"Make sure {LOG_FILE} exists (created by proxy server)")
    print("Press Ctrl+C to stop")
    
    try:
        with ReusableTCPServer(("", port), DashboardHandler) as httpd:
            try:
                httpd.serve_forever()
            except KeyboardInterrupt:
                print("\nShutting down dashboard server...")
                httpd.shutdown()
    except PermissionError:
        print(f"\nError: Permission denied. Cannot bind to port {port}.")
        print("This might require administrator/root privileges.")
        print(f"Try running with sudo (Linux/Mac) or as Administrator (Windows),")
        print(f"or use a port above 1024 (e.g., {port + 1000})")
        sys.exit(1)
    except OSError as e:
        print(f"\nError: Could not start server on port {port}: {e}")
        print(f"Try using a different port: python3 {sys.argv[0]} <port>")
        sys.exit(1)

if __name__ == "__main__":
    main()

