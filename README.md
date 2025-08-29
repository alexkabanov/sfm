Simple file manager
===================

## Build

```Shell
make
```

## Usage

`sfm [PARAMS...] [FILE...]`

Select file mode `sfm -f`.
Select directory mode `sfm -d`.


## Key bindings

| Key           | Action                         |
|:--------------|:-------------------------------|
| `Up`          | Up                             |
| `Dn`          | Down                           |
| `Lt`          | Parent                         |
| `Rt`          | Open                           |
| `Home`, `g`   | Top                            |
| `Down`, `S-g` | End                            |
| `PgUp`        | Page up                        |
| `PgDn`        | Page down                      |
| `~`           | Go HOME                        |
| `.`           | Toggle hidden                  |
| `d`           | Detail mode toggle             |
| `/`           | Filter                         |
| `s`           | Sort                           |
| `m`           | Mark                           |
| `S-x`         | Cut                            |
| `S-c`         | Copy                           |
| `S-v`         | Paste                          |
| `n`           | New directory                  |
| `r`           | Rename current nodes (massren) |
| `:`           | Run files actions              |
| `Enter`       | Print current nodes and exit   |
| `!`           | Shell                          |
| `Esc`         | Exit prompt                    |
| `?`           | Help                           |
| `q`           | Quit                           |
