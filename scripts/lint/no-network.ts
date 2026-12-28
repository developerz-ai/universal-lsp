/**
 * A serving process — daemon, shim, runner — never reaches the network, and
 * the zero-egress promise to CI and sandboxes rests on that. What connects is a
 * command: `ulsp update` (ADR 0016), `ulsp plugin install|update` (ADR 0018), the
 * opt-in update notice, and `ulsp update --auto=run`, which a session starts once
 * a day as a process of its own (ADR 0033) and never under CI or with --no-daemon.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/, comments
 * stripped. ALLOWED: engine/src/update/** (the networked commands) and
 * engine/src/daemon/socket* (the daemon's local Unix socket / named pipe, ADR
 * 0013). Pinned here, not in an allowlist file, because widening either is an
 * ADR change.
 *
 * Fix: do the work locally. If it truly needs the network it belongs in the
 * update command, and that is an ADR amendment first.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';

/** Repo-relative path prefixes where network code may live. */
export const ALLOWED = ['engine/src/update/', 'engine/src/daemon/socket'];

/** Each entry: the API shape, and the family named in the finding. */
const NETWORK: Array<[RegExp, string]> = [
  [/#\s*include\s*[<"](sys\/socket\.h|netdb\.h|netinet\/\w+\.h|arpa\/inet\.h)[>"]/, 'BSD sockets'],
  [/#\s*include\s*[<"](winsock2?\.h|ws2tcpip\.h|winhttp\.h|wininet\.h)[>"]/i, 'Winsock / WinHTTP'],
  [
    /#\s*include\s*[<"](curl\/\w+\.h|httplib\.h|mbedtls\/(?:ssl|net_sockets)\.h|openssl\/ssl\.h)[>"]/,
    'HTTP / TLS library',
  ],
  // Free calls only: `socket.connect(` and `acceptor.bind(` on local objects are members.
  [/(?<![.\w>:])((?:::)?(?:socket|connect|getaddrinfo|gethostbyname|getnameinfo))\s*\(/, 'sockets'],
  [/\b(asio::ip::\w+|ip::(?:tcp|udp|address)\b)/, 'Asio TCP/UDP'],
  [
    /\b(curl_\w+|WSAStartup|WinHttp\w+|InternetOpen\w*|mbedtls_ssl_\w+|mbedtls_net_\w+|SSL_connect|httplib::\w+)/,
    'HTTP / TLS API',
  ],
];

export const name = 'no-network';
export const describe =
  'engine/, analysis/, daemon/, cli/ open no network connection outside engine/src/update/ (ADR 0016)';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (ALLOWED.some((prefix) => rel.startsWith(prefix))) continue;
    const code = stripComments(tree.text(rel));
    code.forEach((line, index) => {
      for (const [re, family] of NETWORK) {
        const match = re.exec(line);
        if (!match) continue;
        findings.push({
          file: rel,
          line: index + 1,
          message:
            `\`${match[1]}\` is network code (${family}); only engine/src/update/ may reach the ` +
            'network and only engine/src/daemon/socket* may open a local socket (ADR 0016, 0013). ' +
            'Guard: scripts/lint/no-network.ts',
        });
      }
    });
  }
  return findings;
}
