import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const rootDir = path.resolve(__dirname, '..');

const ROUTES = new Map([
    ['/', { file: path.join(__dirname, 'index.html'), type: 'text/html; charset=utf-8' }],
    ['/index.html', { file: path.join(__dirname, 'index.html'), type: 'text/html; charset=utf-8' }],
    [
        '/resources/vazirmatn-ui-regular.ttf',
        { file: path.join(rootDir, 'resources', 'vazirmatn-ui-regular.ttf'), type: 'font/ttf' },
    ],
    [
        '/resources/segah.png',
        { file: path.join(rootDir, 'resources', 'segah.png'), type: 'image/png' },
    ],
]);

const port = Number(process.env.PORT) || 3000;

const server = http.createServer((req, res) => {
    const pathname = new URL(req.url || '/', `http://127.0.0.1:${port}`).pathname;
    const entry = ROUTES.get(pathname);
    if (!entry) {
        res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
        res.end('Not found');
        return;
    }
    fs.readFile(entry.file, (err, data) => {
        if (err) {
            res.writeHead(500, { 'Content-Type': 'text/plain; charset=utf-8' });
            res.end('Internal server error');
            return;
        }
        res.writeHead(200, {
            'Content-Type': entry.type,
            'Cache-Control': 'no-cache',
        });
        res.end(data);
    });
});

server.listen(port, '0.0.0.0', () => {
    console.log(`Segah Windows 11 style preview listening on http://localhost:${port}`);
});
