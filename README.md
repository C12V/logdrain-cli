# logdrain-cli

CLI em C++20 para extração de templates de log com árvore de prefixo Drain e detecção streaming de anomalias com algoritmo de Welford e EWMA Z-Score.

## Arquitetura

### Pre-processamento (`parser.cpp`)

Antes da inserção na árvore, cada linha passa por:

- Truncagem em `max_line_length` (padrão: 16384 bytes) para conter uso de memória em linhas anomalas.
- Extração opcional de timestamp (ISO-8601 ou syslog). Linhas sem timestamp são processadas normalmente.
- Detecção de severidade (`TRACE`, `DEBUG`, `INFO`, `WARN`, `ERROR`, `FATAL`).
- Extração de latência em campos como `latency=42ms`, `duration=1.5s`, `elapsed=500us`, `rt=12ms` ou `took 34ms`.
- Mascaramento deterministico sem backtracking de regex:
  - UUIDs -> `<UUID>`
  - IPv4 (com porta opcional) e IPv6 -> `<IP>`
  - Literais hexadecimais -> `<HEX>`
  - Números inteiros, decimais e valores com unidade -> `<NUM>` / `<NUM>ms`
  - Pares `chave=valor` preservam a chave e mascaram apenas o valor.
  - Segmentos numericos em paths (`/users/48291`) viram `/users/<NUM>`.

Linhas vazias ou contendo apenas espacos são contabilizadas em `empty_lines` e ignoradas.

### Árvore Drain (`drain.cpp`)

A árvore de prefixo tem profundidade fixa controlada por `--depth` (padrão: 4, ou seja, 2 níveis de prefixo após o balde de comprimento):

1. Nível 1: quantidade de tokens da mensagem mascarada.
2. Níveis intermediarios: até `depth - 2` tokens iniciais. Prefixos com digitos ou marcadores (`<NUM>`, `<IP>`, `<UUID>`, `<HEX>`) são encaminhados para o ramo `<*>`.
3. Controle de cardinalidade: quando um no atinge `--max-children`, novos prefixos desconhecidos caem no ramo `<*>`, evitando crescimento descontrolado de ramos. `--max-clusters` limita o total de templates em memória.
4. Folha: compara a mensagem com os clusters candidatos usando similaridade de tokens (`correspondencias_exatas / total_de_tokens`). Se `similaridade >= --st`, o cluster e reutilizado e posicoes divergentes são promovidas para `<*>`.

### Detecção de Anomalias (`anomaly.cpp`)

- **Welford**: mantem media, variancia amostral, mínimo e máximo de taxa de erro por janela e de latencias com estabilidade numérica mesmo sob valores com grande deslocamento.
- **EWMA Z-Score**: calcula o desvio `z = (x - media_anterior) / max(std_anterior, piso)` antes de incorporar `x` ao estado da media movel exponencial. Assim, um pico isolado não dilui o próprio score.
- **Tipos de incidente**:
  - `error_rate_spike`: taxa de erro da janela acima do limiar `z_threshold` após `warmup_windows`.
  - `latency_outlier`: latência individual acima do limiar `z_threshold` após o aquecimento de amostras de latência.
  - `new_template`: cluster recem-criado após `new_template_warmup` linhas.

Ao final da leitura, `flush_window()` avalia a janela parcial restante para que picos proximos ao EOF não sejam descartados.

## Calibragem de Limiares

| Parâmetro | Padrão | Orientacao |
| --- | --- | --- |
| `--depth` | `4` | Aumente para `5` em logs com prefixos fixos longos (`service component action`). |
| `--st` | `0.5` | Reduza (`0.35`-`0.45`) para agrupar mais variacoes; aumente (`0.65`-`0.75`) para separar mensagens parecidas. |
| `--max-children` | `100` | Limite menor (`20`-`50`) contem explosao em logs com muitos nomes dinamicos na primeira posicao. |
| `--window` | `100` | Defina proporcional ao volume por segundo do servico. |
| `--ewma-alpha` | `0.2` | Valores menores (`0.1`) reagem mais devagar a mudancas graduais; maiores (`0.3`-`0.4`) adaptam mais rápido. |
| `--z-threshold` | `3.0` | Use `3.5`-`4.0` para ambientes ruidosos ou `2.5` para alertas mais sensiveis. |
| `--new-template-warmup` | `50` | Em streams curtos ou já estabilizados, ajuste para o número estimado de linhas necessarias para cobrir o fluxo normal. |

## Compilação e Testes

Requer `g++` com suporte a C++20.

```bash
make
make test
make clean
```

## Uso em Pipes Unix

Leitura de arquivo com saída tabular:

```bash
./build/logdrain --file /var/log/app.log --top 15
```

Streaming de `stdin` com saída JSON para `jq`:

```bash
journalctl -u api --since "1 hour ago" -o short-iso \
  | ./build/logdrain --window 200 --z-threshold 3.0 --json \
  | jq '.incidents[] | select(.type == "error_rate_spike")'
```

Inspecao dos templates com maior ocorrencia de erro em logs comprimidos:

```bash
zcat app.log.gz | ./build/logdrain --json | jq '.top_templates | sort_by(-.error_count)[:5]'
```

## Licença

MIT - 2026 Carlos. Veja [LICENSE](LICENSE).
