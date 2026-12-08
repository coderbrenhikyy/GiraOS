# Backtest do motor de clima — GiraOS 2.6

Periodo: 2026-09-07 a 2026-12-06. Observacoes METAR (IEM ASOS); previsoes passadas Open-Meteo Previous Runs.

## temperature_2m — antecedencia 1 dia(s) (tolerancia +-2 C)

| Metodo | MAE | RMSE | % horas dentro de +-2 |
|---|---|---|---|
| fusao GiraOS | 0.98 | 1.38 | 88.1% |
| vies+inv-MSE | 0.98 | 1.38 | 88.2% |
| inv-MSE | 1.04 | 1.44 | 88.2% |
| media | 1.07 | 1.47 | 87.8% |
| icon_seamless | 1.30 | 1.81 | 80.5% |
| ecmwf_ifs025 | 1.32 | 1.72 | 81.3% |
| meteofrance_seamless | 1.40 | 1.87 | 77.3% |
| gem_seamless | 1.48 | 1.96 | 74.2% |
| jma_seamless | 1.48 | 1.99 | 74.7% |
| ukmo_seamless | 1.51 | 2.09 | 73.4% |
| gfs_seamless | 1.70 | 2.40 | 72.7% |

## temperature_2m — antecedencia 2 dia(s) (tolerancia +-2 C)

| Metodo | MAE | RMSE | % horas dentro de +-2 |
|---|---|---|---|
| fusao GiraOS | 1.08 | 1.52 | 84.7% |
| vies+inv-MSE | 1.08 | 1.52 | 84.6% |
| inv-MSE | 1.15 | 1.57 | 85.2% |
| media | 1.18 | 1.61 | 84.6% |
| icon_seamless | 1.41 | 1.94 | 77.1% |
| ecmwf_ifs025 | 1.42 | 1.86 | 78.8% |
| jma_seamless | 1.54 | 2.07 | 73.0% |
| gem_seamless | 1.57 | 2.07 | 71.5% |
| meteofrance_seamless | 1.61 | 2.17 | 72.7% |
| ukmo_seamless | 1.61 | 2.22 | 71.1% |
| gfs_seamless | 1.82 | 2.59 | 69.6% |

## dew_point_2m — antecedencia 1 dia(s) (tolerancia +-2 C)

| Metodo | MAE | RMSE | % horas dentro de +-2 |
|---|---|---|---|
| vies+inv-MSE | 0.85 | 1.15 | 92.3% |
| fusao GiraOS | 0.87 | 1.17 | 91.7% |
| inv-MSE | 0.91 | 1.21 | 91.3% |
| ecmwf_ifs025 | 1.05 | 1.41 | 88.3% |
| icon_seamless | 1.05 | 1.41 | 87.4% |
| media | 1.06 | 1.41 | 87.1% |
| jma_seamless | 1.18 | 1.59 | 84.3% |
| ukmo_seamless | 1.23 | 1.65 | 81.4% |
| gem_seamless | 1.30 | 1.76 | 81.3% |
| meteofrance_seamless | 1.34 | 1.90 | 79.8% |
| gfs_seamless | 2.40 | 3.44 | 62.1% |

## dew_point_2m — antecedencia 2 dia(s) (tolerancia +-2 C)

| Metodo | MAE | RMSE | % horas dentro de +-2 |
|---|---|---|---|
| vies+inv-MSE | 0.95 | 1.28 | 89.1% |
| fusao GiraOS | 0.97 | 1.30 | 88.5% |
| inv-MSE | 0.98 | 1.31 | 89.0% |
| media | 1.13 | 1.51 | 84.6% |
| ecmwf_ifs025 | 1.13 | 1.60 | 85.2% |
| icon_seamless | 1.15 | 1.53 | 84.6% |
| jma_seamless | 1.24 | 1.68 | 83.3% |
| ukmo_seamless | 1.34 | 1.81 | 78.3% |
| gem_seamless | 1.38 | 1.87 | 79.0% |
| meteofrance_seamless | 1.51 | 2.13 | 75.1% |
| gfs_seamless | 2.45 | 3.55 | 61.4% |

## wind_speed_10m — antecedencia 1 dia(s) (tolerancia +-5 km/h)

| Metodo | MAE | RMSE | % horas dentro de +-5 |
|---|---|---|---|
| fusao GiraOS | 3.57 | 4.76 | 75.5% |
| vies+inv-MSE | 3.59 | 4.78 | 75.4% |
| inv-MSE | 3.84 | 5.14 | 72.8% |
| media | 3.90 | 5.20 | 72.2% |
| gfs_seamless | 4.23 | 5.56 | 67.4% |
| ecmwf_ifs025 | 4.50 | 6.00 | 65.3% |
| gem_seamless | 4.57 | 6.00 | 63.5% |
| ukmo_seamless | 4.67 | 6.17 | 63.8% |
| icon_seamless | 4.91 | 6.35 | 60.7% |
| meteofrance_seamless | 4.97 | 6.53 | 60.6% |
| jma_seamless | 5.40 | 6.83 | 54.2% |

## wind_speed_10m — antecedencia 2 dia(s) (tolerancia +-5 km/h)

| Metodo | MAE | RMSE | % horas dentro de +-5 |
|---|---|---|---|
| fusao GiraOS | 3.70 | 4.92 | 73.8% |
| vies+inv-MSE | 3.72 | 4.93 | 73.7% |
| inv-MSE | 3.93 | 5.27 | 71.5% |
| media | 4.01 | 5.35 | 70.7% |
| gfs_seamless | 4.42 | 5.82 | 65.3% |
| ecmwf_ifs025 | 4.59 | 6.13 | 64.1% |
| gem_seamless | 4.65 | 6.09 | 63.0% |
| ukmo_seamless | 4.70 | 6.19 | 63.4% |
| icon_seamless | 5.01 | 6.52 | 59.6% |
| meteofrance_seamless | 5.17 | 6.81 | 59.1% |
| jma_seamless | 5.59 | 7.04 | 52.1% |

## Nowcast de temperatura (ancoragem na ultima observacao)

| Estacao | +h | tau otimo | MAE ancorado | MAE so modelo | MAE persistencia | % dentro +-2 C (ancorado) |
|---|---|---|---|---|---|---|
| SBRJ | 1 | 9 h | 0.49 | 0.88 | 0.47 | 97.8% |
| SBRJ | 2 | 6 h | 0.64 | 0.88 | 0.74 | 96.6% |
| SBRJ | 3 | 6 h | 0.70 | 0.88 | 0.97 | 95.3% |
| SBRJ | 6 | 6 h | 0.81 | 0.88 | 1.55 | 94.1% |
| SBGR | 1 | 6 h | 0.60 | 1.09 | 0.74 | 96.3% |
| SBGR | 2 | 6 h | 0.84 | 1.09 | 1.33 | 91.8% |
| SBGR | 3 | 4 h | 0.96 | 1.09 | 1.84 | 88.9% |
| SBGR | 6 | 3 h | 1.07 | 1.09 | 3.12 | 85.5% |
| SBBR | 1 | 4 h | 0.74 | 1.28 | 0.99 | 94.6% |
| SBBR | 2 | 6 h | 0.93 | 1.28 | 1.69 | 90.3% |
| SBBR | 3 | 6 h | 1.04 | 1.28 | 2.35 | 86.6% |
| SBBR | 6 | 4 h | 1.21 | 1.28 | 4.05 | 82.1% |
| SBPA | 1 | 6 h | 0.54 | 0.99 | 0.73 | 98.4% |
| SBPA | 2 | 6 h | 0.68 | 0.98 | 1.33 | 96.5% |
| SBPA | 3 | 6 h | 0.76 | 0.98 | 1.89 | 94.5% |
| SBPA | 6 | 6 h | 0.87 | 0.98 | 3.30 | 91.9% |
| SBRF | 1 | 12 h | 0.47 | 0.87 | 0.45 | 99.0% |
| SBRF | 2 | 9 h | 0.55 | 0.87 | 0.75 | 98.1% |
| SBRF | 3 | 9 h | 0.59 | 0.87 | 1.02 | 97.9% |
| SBRF | 6 | 12 h | 0.64 | 0.87 | 1.75 | 97.3% |
| SBEG | 1 | 6 h | 0.69 | 1.28 | 0.85 | 95.5% |
| SBEG | 2 | 6 h | 0.88 | 1.28 | 1.46 | 91.6% |
| SBEG | 3 | 6 h | 1.00 | 1.28 | 2.04 | 87.9% |
| SBEG | 6 | 6 h | 1.18 | 1.28 | 3.55 | 82.9% |
