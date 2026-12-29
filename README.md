# gfire

Fogata nocturna ASCII en **C puro** con **TrueColor (24-bit)** y paleta **Gruvbox Material** (`#282828`), sin dependencias externas ni flags.

![gfire](assets/preview.png)

## Qué incluye

- Llamas con simulación de calor y degradado real (`cream` → `yellow` → `orange` → `red` → `#282828`).
- Troncos, brasas, chispas ascendentes y humo sobre las llamas.
- Pinos silueta a los lados del campamento, estrellas de colores, luna creciente y luciérnagas.

## Compilar e instalar

```bash
make
make install   # instala en ~/.local/bin/gfire
```

## Uso

```bash
gfire
```

## Controles en vivo

- `f`: avivar el fuego
- `Space` / `p`: pausar / reanudar
- `r`: regenerar escena
- `q` / `Esc` / `Ctrl+C`: salir
