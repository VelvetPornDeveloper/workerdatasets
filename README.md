# workerdatasets

RandomX fast mode dataset dosyalari burada GitHub Release asseti olarak tutulur
(seed basina `<seed>.bin`). Otomatik uretilir/yuklenir; repoya dosya commit edilmez.

## Otomatik dataset üretimi (GitHub Actions)

`.github/workflows/build-dataset.yml` — `workflow_dispatch` ile `seed` girdisi alır.
Mining sunucusu havuzdan yeni seed'i öğrenince bunu tetikler:

```
gh workflow run build-dataset.yml -R VelvetPornDeveloper/workerdatasets -f seed=<64-hex>
```

Action: RandomX v1.2.3 + exporter'ı derler → `--export-dataset <seed>` ile dataset'i
üretir → 2 GiB sınırı için parçalara böler (`<seed>.bin.0`, `<seed>.bin.1`) + manifest
(`<seed>.json`) → bu repo'nun `dataset` release'ine yükler, eski seed'leri siler.
İstemciler Cloudflare Worker proxy'si üzerinden indirir; parçalar tek dosya gibi sunulur.
