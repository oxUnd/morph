# Dagre 3.1.5

Browser and ES-module bundles from `@dagrejs/dagre@3.1.5` (MIT). Only the trailing
source-map comments were removed; the unused maps are not distributed.
Source: https://github.com/dagrejs/dagre
Archive: https://registry.npmjs.org/@dagrejs/dagre/-/dagre-3.1.5.tgz
Archive SHA-256: `dc352ee4e09d57d057d1770426dde7a3e5a736cbf6b82dda228e8abf5929df89`.

The bundles include graphlib. Retain LICENSE and dagre.min.js.LEGAL.txt when
redistributing. Web workers and the bounded native QuickJS adapter execute the
same layout policy in `src/canvas/layout.js`.
The native adapter supplies JSON-only `structuredClone` for Dagre's generated
plain node/edge labels. It exposes no operating-system or network bindings.
