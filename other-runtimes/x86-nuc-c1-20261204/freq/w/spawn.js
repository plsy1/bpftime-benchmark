const { execFileSync } = require('child_process');
const n = parseInt(process.argv[2]);
for (let i = 0; i < n; i++) execFileSync('true');
