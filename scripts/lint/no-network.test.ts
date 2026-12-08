import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './no-network.ts';

describe('no-network', () => {
  it('flags every network shape, one finding per line, with its line', async () => {
    const fx = await fixture({
      'engine/src/mcp/a.cpp': [
        '#include <sys/socket.h>',
        '#include <netdb.h>',
        'int s = socket(AF_INET, SOCK_STREAM, 0);',
        '::connect(s, addr, len);',
        'getaddrinfo("github.com", "443", &hints, &res);',
        'asio::ip::tcp::socket sock(io);',
        'curl_easy_perform(handle);',
        'mbedtls_ssl_handshake(&ssl);',
        '#include <winsock2.h>',
        'WinHttpOpen(L"ulsp", 0, 0, 0, 0);',
      ].join('\n'),
      'analysis/src/b.cpp': '#include <curl/curl.h>\n',
      'daemon/main.cpp': 'WSAStartup(MAKEWORD(2, 2), &data);\n',
      'cli/main.cpp': 'using asio::ip::tcp;\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(
      [
        'engine/src/mcp/a.cpp:1',
        'engine/src/mcp/a.cpp:2',
        'engine/src/mcp/a.cpp:3',
        'engine/src/mcp/a.cpp:4',
        'engine/src/mcp/a.cpp:5',
        'engine/src/mcp/a.cpp:6',
        'engine/src/mcp/a.cpp:7',
        'engine/src/mcp/a.cpp:8',
        'engine/src/mcp/a.cpp:9',
        'engine/src/mcp/a.cpp:10',
        'analysis/src/b.cpp:1',
        'daemon/main.cpp:1',
        'cli/main.cpp:1',
      ].sort(),
    );
    fx.dispose();
  });

  it('allows the update module and the daemon socket files, and nothing beside them', async () => {
    const fx = await fixture({
      'engine/src/update/socket.cpp': 'int s = socket(AF_INET, SOCK_STREAM, 0);\n',
      'engine/src/update/stream.cpp': 'mbedtls_ssl_handshake(&ssl);\n',
      'engine/src/daemon/socket_posix.cpp': '#include <sys/socket.h>\n',
      'engine/src/daemon/shim.cpp': '#include <sys/socket.h>\n',
      'engine/include/engine/update/http.hpp': '#include <netdb.h>\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'engine/include/engine/update/http.hpp:1',
      'engine/src/daemon/shim.cpp:1',
    ]);
    fx.dispose();
  });

  it('passes look-alikes: members, prose, other trees', async () => {
    const fx = await fixture({
      'engine/src/ok.cpp': [
        'socket_.connect(endpoint);',
        'acceptor->connect(x);',
        'dispatcher.on_connect(cb);',
        'auto s = make_socket();',
        'asio::local::stream_protocol::socket local(io);',
        '// never call socket() or getaddrinfo() here',
        '/* curl_easy_init',
        '   mbedtls_ssl_setup */ int x = 1;',
      ].join('\n'),
      'graph-lite/src/x.cpp': 'socket(1, 2, 3);\n',
      'tests/engine/update/fixture_server.hpp': 'asio::ip::tcp::acceptor a(io);\n',
    });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});
