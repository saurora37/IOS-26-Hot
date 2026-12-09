#!/bin/bash
# 0183: kick modes 7/8 - 7 = autorefresh only (no CTL write), 8 = hands-off
# control; both skip the kernel DSI re-init so ABL/shim state stays live.
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$DIR/0183-sweet-fb-kick-ar.patch"
cat > "$OUT" <<'B64EOF'
H4sIANNaGWsC/61WbW/iRhD+TH7FXKRU9tkua0PAISFKyJErKupVTdpT1Z6Qsdd4hV/Qeh2OtvffO7u2D47wpqp8sGE9M7vPM888xrIs8JosmzPR/JHylMZNjyfNpyWl4pF7CZ0WYUj59/5icWYYBkxPjL27A8u23a5pd8BQXxwb7u7OoNFgIWhvcpk0CXI24ZSlTNBgkqU+1eFvGdLY8xj6IHhBrzdiwukk8tIgC8NJUCQLTb8+s3YU0LSCpaLlTIQeTq3b8CMLRGSqUMDP1tMfKJtFwtxe/iVbDlaC5riHgYnNt0Bst9WDJAtoDrd96MKc0gWIiELMXijcD8bNPGIJvHsaQS48QeFtU+VKEr4CwGPOmT+HG+hKAuTzUwGo2P+M4IskEi/yFsYE6S23TRKWTXjQcjTymdwPiUMI+XU8BgPwt+2WHCP830bvCVi3kBUcwrUCEBr7i5qImLMA71Mvx84icqvGpTZY8q8bXJYbqIYoNDvhwM0N2B0d/oGdbMB3eLxH/BR6ecJ9ezltudcBbg7k2jtzf45WFaf7WblWOgEXWK4UImWbWyhc8LNU8CyutLFTGm/64NbaOEKh0fjfODy021ESDyUfY1EJM18y4UevyahMwkdVgd1TlD8PAYk0YVHEuDj66fkRjYLNZpSbEMZFHkkxelxIimHfuToDdy1zx22bUu14HuVlTvvSlFbmXBLTbldWtqfQVXtzXq5UIVsvXUsha0w59eYKqULR7W24iVeIjNOQ0zyCLI1XJqT0BYdKZAWy8fA8rj3kZBB21Y21smI68/zVJJjOoN8HsuU6B0sOVElcIaVMaicxXsNyN2G9kjviyiBg+SL2VrDkaPLgCfDieg7qashXQEOviEWvqkZ6ipiys7CMaKoGasHpC8uKHB9S4FQwToO64RK6crgK7f7modnZrlJnSVzZ/cuWaXdl+zsd03ar9qtejj68o4hAw/krW7yT5ZtyfOX7xo88DskftuN+KrmrF66cT6VGcCggia9LX25s1zKMMiqJpV+nC47hoZagwtF0M/ymr99r54jFgXn/4jOSRcqbvOZCXbnfvyAuLvryZyyvf6bnawuR6a296RtZEOTq5vG6BFQltodXziMx975nFPX6dvqOuIcyzjoYVxnNsXrfCJzcPxyr+238gNRWeXqCeTgeAQ4rIk6vi5Op61t/jeRfoomaLQ1JR40kcRUy+jDOZtr508fh8BnGw/f3D7/34CI/x5Ay4svZv5M+BukcCgAA
B64EOF
python3 - "$OUT" <<'PYEOF'
import base64, gzip, sys
p = sys.argv[1]
raw = open(p, 'rb').read().strip()
open(p, 'wb').write(gzip.decompress(base64.b64decode(raw)))
PYEOF
echo "0183: generated $OUT ($(wc -c < "$OUT") bytes)"
