// Lets plain `node` run the runtime's TypeScript sources: they import each
// other as "./x.js" (what tsc emits); map those to the .ts files.
import { register } from "node:module";

register(
    "data:text/javascript," +
        encodeURIComponent(`
export async function resolve(specifier, context, next) {
    try {
        return await next(specifier, context);
    } catch (e) {
        if (/^\\.{1,2}\\//.test(specifier) && specifier.endsWith(".js")) return next(specifier.slice(0, -3) + ".ts", context);
        throw e;
    }
}`),
);
