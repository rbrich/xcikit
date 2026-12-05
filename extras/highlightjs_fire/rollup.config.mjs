import { createRequire } from 'module';

const require = createRequire(import.meta.url);
const hljsVersion = require('highlight.js/package.json').version;
const banner = `/*! \`fire\` grammar built and tested with Highlight.js ${hljsVersion} */\n`;

export default {
    input: 'src/languages/fire.js',
    output: [
        {
            file: 'dist/fire.es.js',
            format: 'es',
            banner
        },
        {
            file: 'dist/fire.cjs',
            format: 'cjs',
            exports: 'default',
            banner
        },
        {
            file: 'dist/fire.js',
            format: 'iife',
            name: 'hljsFire',
            banner,
            footer: 'hljs.registerLanguage("fire", hljsFire);'
        }
    ]
};
