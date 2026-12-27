# logdrain-cli

CLI em C++20 para extracao de templates de log com arvore de prefixo Drain e deteccao streaming de anomalias com algoritmo de Welford e EWMA Z-Score.

## Arquitetura

### Pre-processamento (`parser.cpp`)

Antes da insercao na arvore, cada linha passa por:

- Truncagem em `max_line_length` (padrao: 16384 bytes) para conter uso de memoria em linhas anomalas.
- Extracao opcional de timestamp (ISO-8601 ou syslog). Linhas sem timestamp sao processadas normalmente.
- Deteccao de severidade (`TRACE`, `DEBUG`, `INFO`, `WARN`, `ERROR`, `FATAL`).
- Extracao de latencia em campos como `latency=42ms`, `duration=1.5s`, `elapsed=500us`, `rt=12ms` ou `took 34ms`.
- Mascaramento deterministico sem backtracking de regex:
  - UUIDs -> `<UUID>`
  - IPv4 (com porta opcional) e IPv6 -> `<IP>`
  - Literais hexadecimais -> `<HEX>`
  - Numeros inteiros, decimais e valores com unidade -> `<NUM>` / `<NUM>ms`
  - Pares `chave=valor` preservam a chave e mascaram apenas o valor.
  - Segmentos numericos em paths (`/users/48291`) viram `/users/<NUM>`.

Linhas vazias ou contendo apenas espacos sao contabilizadas em `empty_lines` e ignoradas.

### Arvore Drain (`drain.cpp`)

A arvore de prefixo tem profundidade fixa controlada por `--depth` (padrao: 4, ou seja, 2 niveis de prefixo apos o balde de comprimento):

1. Nivel 1: quantidade de tokens da mensagem mascarada.
2. Niveis intermediarios: ate `depth - 2` tokens iniciais. Prefixos com digitos ou marcadores (`<NUM>`, `<IP>`, `<UUID>`, `<HEX>`) sao encaminhados para o ramo `<*>`.
3. Controle de cardinalidade: quando um no atinge `--max-children`, novos prefixos desconhecidos caem no ramo `<*>`, evitando crescimento descontrolado de ramos. `--max-clusters` limita o total de templates em memoria.
4. Folha: compara a mensagem com os clusters candidatos usando similaridade de tokens (`correspondencias_exatas / total_de_tokens`). Se `similaridade >= --st`, o cluster e reutilizado e posicoes divergentes sao promovidas para `<*>`.

### Deteccao de Anomalias (`anomaly.cpp`)

- **Welford**: mantem media, variancia amostral, minimo e maximo de taxa de erro por janela e de latencias com estabilidade numerica mesmo sob valores com grande deslocamento.
- **EWMA Z-Score**: calcula o desvio `z = (x - media_anterior) / max(std_anterior, piso)` antes de incorporar `x` ao estado da media movel exponencial. Assim, um pico isolado nao dilui o proprio score.
- **Tipos de incidente**:
  - `error_rate_spike`: taxa de erro da janela acima do limiar `z_threshold` apos `warmup_windows`.
  - `latency_outlier`: latencia individual acima do limiar `z_threshold` apos o aquecimento de amostras de latencia.
  - `new_template`: cluster recem-criado apos `new_template_warmup` linhas.

Ao final da leitura, `flush_window()` avalia a janela parcial restante para que picos proximos ao EOF nao sejam descartados.

## Calibragem de Limiares

| Parametro | Padrao | Orientacao |
| --- | --- | --- |
| `--depth` | `4` | Aumente para `5` em logs com prefixos fixos longos (`service component action`). |
| `--st` | `0.5` | Reduza (`0.35`-`0.45`) para agrupar mais variacoes; aumente (`0.65`-`0.75`) para separar mensagens parecidas. |
| `--max-children` | `100` | Limite menor (`20`-`50`) contem explosao em logs com muitos nomes dinamicos na primeira posicao. |
| `--window` | `100` | Defina proporcional ao volume por segundo do servico. |
| `--ewma-alpha` | `0.2` | Valores menores (`0.1`) reagem mais devagar a mudancas graduais; maiores (`0.3`-`0.4`) adaptam mais rapido. |
| `--z-threshold` | `3.0` | Use `3.5`-`4.0` para ambientes ruidosos ou `2.5` para alertas mais sensiveis. |
| `--new-template-warmup` | `50` | Em streams curtos ou ja estabilizados, ajuste para o numero estimado de linhas necessarias para cobrir o fluxo normal. |

## Compilacao e Testes

Requer `g++` com suporte a C++20.

```bash
make
make test
make clean
```

## Uso em Pipes Unix

Leitura de arquivo com saida tabular:

```bash
./build/logdrain --file /var/log/app.log --top 15
```

Streaming de `stdin` com saida JSON para `jq`:

```bash
journalctl -u api --since "1 hour ago" -o short-iso \
  | ./build/logdrain --window 200 --z-threshold 3.0 --json \
  | jq '.incidents[] | select(.type == "error_rate_spike")'
```

Inspecao dos templates com maior ocorrencia de erro em logs comprimidos:

```bash
zcat app.log.gz | ./build/logdrain --json | jq '.top_templates | sort_by(-.error_count)[:5]'
```

## Licenca

MIT - 2026 Carlos. Veja [LICENSE](LICENSE).
