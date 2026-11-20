# Native benchmark comparison

Baseline: `/home/ubuntu/LevelDBProject2/results/native-bench/20261119-enterprise-formal-baseline-fixedscan` (689b68b4589e50235e45d117a6bf739fc5db2964, formal)
Current: `/home/ubuntu/LevelDBProject2/results/native-bench/20261119-enterprise-formal-current-fixedscan` (689b68b4589e50235e45d117a6bf739fc5db2964, formal)
Source tree SHA-256: baseline `d4fe556266a1b332750256991ec63feafddc4f708bb70a61b53fbe39985551f6`, current `5bc61b366d4afc48d14b2d6d71b7027925b8f8471e1519ec7b4f00d7291bd821`
Cgroup memory failcnt: baseline `0`, current `0`

## Cases

| Case | Metric | Baseline | Current | Change | Status |
|---|---|---:|---:|---:|---|
| aggregate | aggregate.avg.series_1.window_1.first.elapsed_us_p50 | 77.598 | 14.902 | -80.80% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.first.elapsed_us_p95 | 77.598 | 14.902 | -80.80% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.first.elapsed_us_p99 | 77.598 | 14.902 | -80.80% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.first.first_row_us_p50 | 5.746 | 0.674 | -88.27% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.first.first_row_us_p95 | 5.746 | 0.674 | -88.27% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.first.first_row_us_p99 | 5.746 | 0.674 | -88.27% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.first.points_per_second | 3221732.5188793526 | 16776271.641390419 | +420.72% | higher is better |
| aggregate | aggregate.avg.series_1.window_1.warm.elapsed_us_p50 | 77.123 | 14.28 | -81.48% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.warm.elapsed_us_p95 | 77.427 | 14.7 | -81.01% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.warm.elapsed_us_p99 | 77.427 | 14.7 | -81.01% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.warm.first_row_us_p50 | 5.648 | 0.631 | -88.83% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.warm.first_row_us_p95 | 5.693 | 0.636 | -88.83% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.warm.first_row_us_p99 | 5.693 | 0.636 | -88.83% | lower is better |
| aggregate | aggregate.avg.series_1.window_1.warm.points_per_second | 3236078.3907629377 | 17253278.122843344 | +433.15% | higher is better |
| aggregate | aggregate.avg.series_1.window_10.first.elapsed_us_p50 | 70.556 | 7.533 | -89.32% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.first.elapsed_us_p95 | 70.556 | 7.533 | -89.32% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.first.elapsed_us_p99 | 70.556 | 7.533 | -89.32% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.first.first_row_us_p50 | 8.102 | 0.926 | -88.57% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.first.first_row_us_p95 | 8.102 | 0.926 | -88.57% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.first.first_row_us_p99 | 8.102 | 0.926 | -88.57% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.first.points_per_second | 3543284.766710131 | 33187309.172972254 | +836.63% | higher is better |
| aggregate | aggregate.avg.series_1.window_10.warm.elapsed_us_p50 | 70.323 | 7.226 | -89.72% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.warm.elapsed_us_p95 | 70.382 | 7.383 | -89.51% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.warm.elapsed_us_p99 | 70.382 | 7.383 | -89.51% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.warm.first_row_us_p50 | 8.019 | 0.937 | -88.32% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.warm.first_row_us_p95 | 8.098 | 0.949 | -88.28% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.warm.first_row_us_p99 | 8.098 | 0.949 | -88.28% | lower is better |
| aggregate | aggregate.avg.series_1.window_10.warm.points_per_second | 3553180.4518224266 | 34225477.44541036 | +863.23% | higher is better |
| aggregate | aggregate.avg.series_1.window_2.first.elapsed_us_p50 | 73.492 | 10.535 | -85.67% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.first.elapsed_us_p95 | 73.492 | 10.535 | -85.67% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.first.elapsed_us_p99 | 73.492 | 10.535 | -85.67% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.first.first_row_us_p50 | 6.022 | 0.702 | -88.34% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.first.first_row_us_p95 | 6.022 | 0.702 | -88.34% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.first.first_row_us_p99 | 6.022 | 0.702 | -88.34% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.first.points_per_second | 3401730.800631361 | 23730422.401518747 | +597.60% | higher is better |
| aggregate | aggregate.avg.series_1.window_2.warm.elapsed_us_p50 | 73.215 | 10.267 | -85.98% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.warm.elapsed_us_p95 | 73.451 | 10.378 | -85.87% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.warm.elapsed_us_p99 | 73.451 | 10.378 | -85.87% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.warm.first_row_us_p50 | 5.948 | 0.673 | -88.69% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.warm.first_row_us_p95 | 6.036 | 0.68 | -88.73% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.warm.first_row_us_p99 | 6.036 | 0.68 | -88.73% | lower is better |
| aggregate | aggregate.avg.series_1.window_2.warm.points_per_second | 3409106.405029114 | 24218939.21046258 | +610.42% | higher is better |
| aggregate | aggregate.avg.series_1.window_250.first.elapsed_us_p50 | 69.123 | 6.06 | -91.23% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.first.elapsed_us_p95 | 69.123 | 6.06 | -91.23% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.first.elapsed_us_p99 | 69.123 | 6.06 | -91.23% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.first.first_row_us_p50 | 69.004 | 5.954 | -91.37% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.first.first_row_us_p95 | 69.004 | 5.954 | -91.37% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.first.first_row_us_p99 | 69.004 | 5.954 | -91.37% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.first.points_per_second | 3616741.1715348 | 41254125.412541255 | +1040.64% | higher is better |
| aggregate | aggregate.avg.series_1.window_250.warm.elapsed_us_p50 | 68.87 | 6.13 | -91.10% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.warm.elapsed_us_p95 | 68.925 | 6.236 | -90.95% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.warm.elapsed_us_p99 | 68.925 | 6.236 | -90.95% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.warm.first_row_us_p50 | 68.779 | 6.02 | -91.25% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.warm.first_row_us_p95 | 68.833 | 6.082 | -91.16% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.warm.first_row_us_p99 | 68.833 | 6.082 | -91.16% | lower is better |
| aggregate | aggregate.avg.series_1.window_250.warm.points_per_second | 3628578.6857287996 | 40433446.54698367 | +1014.31% | higher is better |
| aggregate | aggregate.avg.series_1.window_5.first.elapsed_us_p50 | 71.056 | 8.076 | -88.63% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.first.elapsed_us_p95 | 71.056 | 8.076 | -88.63% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.first.elapsed_us_p99 | 71.056 | 8.076 | -88.63% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.first.first_row_us_p50 | 6.791 | 0.798 | -88.25% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.first.first_row_us_p95 | 6.791 | 0.798 | -88.25% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.first.first_row_us_p99 | 6.791 | 0.798 | -88.25% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.first.points_per_second | 3518351.7225850034 | 30955918.771669142 | +779.84% | higher is better |
| aggregate | aggregate.avg.series_1.window_5.warm.elapsed_us_p50 | 70.819 | 7.768 | -89.03% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.warm.elapsed_us_p95 | 71.304 | 7.952 | -88.85% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.warm.elapsed_us_p99 | 71.304 | 7.952 | -88.85% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.warm.first_row_us_p50 | 6.743 | 0.772 | -88.55% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.warm.first_row_us_p95 | 6.952 | 0.782 | -88.75% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.warm.first_row_us_p99 | 6.952 | 0.782 | -88.75% | lower is better |
| aggregate | aggregate.avg.series_1.window_5.warm.points_per_second | 3519267.992257611 | 31663605.85143436 | +799.72% | higher is better |
| aggregate | aggregate.avg.series_1000.window_1.first.elapsed_us_p50 | 107091.0 | 50427.3 | -52.91% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.first.elapsed_us_p95 | 107091.0 | 50427.3 | -52.91% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.first.elapsed_us_p99 | 107091.0 | 50427.3 | -52.91% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.first.first_row_us_p50 | 6433.33 | 1217.35 | -81.08% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.first.first_row_us_p95 | 6433.33 | 1217.35 | -81.08% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.first.first_row_us_p99 | 6433.33 | 1217.35 | -81.08% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.first.points_per_second | 2334463.213528681 | 4957632.076276144 | +112.37% | higher is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.elapsed_us_p50 | 107014.0 | 50361.0 | -52.94% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.elapsed_us_p95 | 107398.0 | 50472.6 | -53.00% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.elapsed_us_p99 | 107398.0 | 50472.6 | -53.00% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.first_row_us_p50 | 6419.64 | 1199.33 | -81.32% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.first_row_us_p95 | 6477.93 | 1208.39 | -81.35% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.first_row_us_p99 | 6477.93 | 1208.39 | -81.35% | lower is better |
| aggregate | aggregate.avg.series_1000.window_1.warm.points_per_second | 2331959.032143723 | 4958664.572126751 | +112.64% | higher is better |
| aggregate | aggregate.avg.series_1000.window_10.first.elapsed_us_p50 | 98852.4 | 41486.4 | -58.03% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.first.elapsed_us_p95 | 98852.4 | 41486.4 | -58.03% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.first.elapsed_us_p99 | 98852.4 | 41486.4 | -58.03% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.first.first_row_us_p50 | 9593.93 | 2514.07 | -73.80% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.first.first_row_us_p95 | 9593.93 | 2514.07 | -73.80% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.first.first_row_us_p99 | 9593.93 | 2514.07 | -73.80% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.first.points_per_second | 2529023.0687368237 | 6026071.194415519 | +138.28% | higher is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.elapsed_us_p50 | 98868.7 | 41259.9 | -58.27% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.elapsed_us_p95 | 99014.7 | 41360.6 | -58.23% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.elapsed_us_p99 | 99014.7 | 41360.6 | -58.23% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.first_row_us_p50 | 9588.87 | 2488.5 | -74.05% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.first_row_us_p95 | 9677.57 | 2522.89 | -73.93% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.first_row_us_p99 | 9677.57 | 2522.89 | -73.93% | lower is better |
| aggregate | aggregate.avg.series_1000.window_10.warm.points_per_second | 2526740.4946549335 | 6051766.813321149 | +139.51% | higher is better |
| aggregate | aggregate.avg.series_1000.window_2.first.elapsed_us_p50 | 102840.0 | 45926.7 | -55.34% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.first.elapsed_us_p95 | 102840.0 | 45926.7 | -55.34% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.first.elapsed_us_p99 | 102840.0 | 45926.7 | -55.34% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.first.first_row_us_p50 | 6896.03 | 1364.87 | -80.21% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.first.first_row_us_p95 | 6896.03 | 1364.87 | -80.21% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.first.first_row_us_p99 | 6896.03 | 1364.87 | -80.21% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.first.points_per_second | 2430960.715674835 | 5443456.63851311 | +123.92% | higher is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.elapsed_us_p50 | 102742.0 | 45676.4 | -55.54% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.elapsed_us_p95 | 102825.0 | 45840.2 | -55.42% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.elapsed_us_p99 | 102825.0 | 45840.2 | -55.42% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.first_row_us_p50 | 6781.66 | 1351.1 | -80.08% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.first_row_us_p95 | 6815.67 | 1371.29 | -79.88% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.first_row_us_p99 | 6815.67 | 1371.29 | -79.88% | lower is better |
| aggregate | aggregate.avg.series_1000.window_2.warm.points_per_second | 2431729.2026359946 | 5463489.683838778 | +124.68% | higher is better |
| aggregate | aggregate.avg.series_1000.window_250.first.elapsed_us_p50 | 97916.2 | 40260.2 | -58.88% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.first.elapsed_us_p95 | 97916.2 | 40260.2 | -58.88% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.first.elapsed_us_p99 | 97916.2 | 40260.2 | -58.88% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.first.first_row_us_p50 | 97907.1 | 40245.6 | -58.89% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.first.first_row_us_p95 | 97907.1 | 40245.6 | -58.89% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.first.first_row_us_p99 | 97907.1 | 40245.6 | -58.89% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.first.points_per_second | 2553203.6578216883 | 6209606.509654697 | +143.21% | higher is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.elapsed_us_p50 | 98332.5 | 40541.9 | -58.77% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.elapsed_us_p95 | 98347.7 | 41019.5 | -58.29% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.elapsed_us_p99 | 98347.7 | 41019.5 | -58.29% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.first_row_us_p50 | 98323.2 | 40527.0 | -58.78% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.first_row_us_p95 | 98338.9 | 41004.6 | -58.30% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.first_row_us_p99 | 98338.9 | 41004.6 | -58.30% | lower is better |
| aggregate | aggregate.avg.series_1000.window_250.warm.points_per_second | 2542197.943666927 | 6130350.876762783 | +141.14% | higher is better |
| aggregate | aggregate.avg.series_1000.window_5.first.elapsed_us_p50 | 99981.7 | 42514.0 | -57.48% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.first.elapsed_us_p95 | 99981.7 | 42514.0 | -57.48% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.first.elapsed_us_p99 | 99981.7 | 42514.0 | -57.48% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.first.first_row_us_p50 | 7842.78 | 1791.22 | -77.16% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.first.first_row_us_p95 | 7842.78 | 1791.22 | -77.16% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.first.first_row_us_p99 | 7842.78 | 1791.22 | -77.16% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.first.points_per_second | 2500457.583737824 | 5880415.863009832 | +135.17% | higher is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.elapsed_us_p50 | 99805.5 | 42520.7 | -57.40% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.elapsed_us_p95 | 100104.0 | 42713.3 | -57.33% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.elapsed_us_p99 | 100104.0 | 42713.3 | -57.33% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.first_row_us_p50 | 7857.25 | 1752.58 | -77.69% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.first_row_us_p95 | 7907.23 | 1807.66 | -77.14% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.first_row_us_p99 | 7907.23 | 1807.66 | -77.14% | lower is better |
| aggregate | aggregate.avg.series_1000.window_5.warm.points_per_second | 2501131.7621223605 | 5858560.29395912 | +134.24% | higher is better |
| aggregate | aggregate.avg.series_8.window_1.first.elapsed_us_p50 | 650.919 | 143.12 | -78.01% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.first.elapsed_us_p95 | 650.919 | 143.12 | -78.01% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.first.elapsed_us_p99 | 650.919 | 143.12 | -78.01% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.first.first_row_us_p50 | 41.773 | 3.83 | -90.83% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.first.first_row_us_p95 | 41.773 | 3.83 | -90.83% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.first.first_row_us_p99 | 41.773 | 3.83 | -90.83% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.first.points_per_second | 3072578.923030362 | 13974287.311347121 | +354.81% | higher is better |
| aggregate | aggregate.avg.series_8.window_1.warm.elapsed_us_p50 | 647.835 | 141.558 | -78.15% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.warm.elapsed_us_p95 | 654.47 | 142.429 | -78.24% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.warm.elapsed_us_p99 | 654.47 | 142.429 | -78.24% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.warm.first_row_us_p50 | 41.504 | 3.653 | -91.20% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.warm.first_row_us_p95 | 41.638 | 3.724 | -91.06% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.warm.first_row_us_p99 | 41.638 | 3.724 | -91.06% | lower is better |
| aggregate | aggregate.avg.series_8.window_1.warm.points_per_second | 3071477.111736498 | 14085151.785116926 | +358.58% | higher is better |
| aggregate | aggregate.avg.series_8.window_10.first.elapsed_us_p50 | 578.03 | 73.338 | -87.31% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.first.elapsed_us_p95 | 578.03 | 73.338 | -87.31% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.first.elapsed_us_p99 | 578.03 | 73.338 | -87.31% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.first.first_row_us_p50 | 60.492 | 6.276 | -89.63% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.first.first_row_us_p95 | 60.492 | 6.276 | -89.63% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.first.first_row_us_p99 | 60.492 | 6.276 | -89.63% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.first.points_per_second | 3460028.0262270127 | 27270991.84597344 | +688.17% | higher is better |
| aggregate | aggregate.avg.series_8.window_10.warm.elapsed_us_p50 | 576.138 | 71.5 | -87.59% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.warm.elapsed_us_p95 | 582.217 | 72.46 | -87.55% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.warm.elapsed_us_p99 | 582.217 | 72.46 | -87.55% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.warm.first_row_us_p50 | 60.333 | 5.943 | -90.15% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.warm.first_row_us_p95 | 60.433 | 6.085 | -89.93% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.warm.first_row_us_p99 | 60.433 | 6.085 | -89.93% | lower is better |
| aggregate | aggregate.avg.series_8.window_10.warm.points_per_second | 3453172.8183501605 | 27785495.971103087 | +704.64% | higher is better |
| aggregate | aggregate.avg.series_8.window_2.first.elapsed_us_p50 | 612.146 | 110.645 | -81.93% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.first.elapsed_us_p95 | 612.146 | 110.645 | -81.93% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.first.elapsed_us_p99 | 612.146 | 110.645 | -81.93% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.first.first_row_us_p50 | 43.855 | 4.335 | -90.12% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.first.first_row_us_p95 | 43.855 | 4.335 | -90.12% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.first.first_row_us_p99 | 43.855 | 4.335 | -90.12% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.first.points_per_second | 3267194.4274731847 | 18075828.09887478 | +453.25% | higher is better |
| aggregate | aggregate.avg.series_8.window_2.warm.elapsed_us_p50 | 609.816 | 104.282 | -82.90% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.warm.elapsed_us_p95 | 610.627 | 105.169 | -82.78% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.warm.elapsed_us_p99 | 610.627 | 105.169 | -82.78% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.warm.first_row_us_p50 | 43.65 | 3.938 | -90.98% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.warm.first_row_us_p95 | 43.792 | 4.058 | -90.73% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.warm.first_row_us_p99 | 43.792 | 4.058 | -90.73% | lower is better |
| aggregate | aggregate.avg.series_8.window_2.warm.points_per_second | 3277949.642498617 | 19155253.328225266 | +484.37% | higher is better |
| aggregate | aggregate.avg.series_8.window_250.first.elapsed_us_p50 | 573.942 | 63.643 | -88.91% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.first.elapsed_us_p95 | 573.942 | 63.643 | -88.91% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.first.elapsed_us_p99 | 573.942 | 63.643 | -88.91% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.first.first_row_us_p50 | 573.757 | 63.399 | -88.95% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.first.first_row_us_p95 | 573.757 | 63.399 | -88.95% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.first.first_row_us_p99 | 573.757 | 63.399 | -88.95% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.first.points_per_second | 3484672.667273 | 31425294.219317127 | +801.81% | higher is better |
| aggregate | aggregate.avg.series_8.window_250.warm.elapsed_us_p50 | 567.136 | 62.86 | -88.92% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.warm.elapsed_us_p95 | 569.924 | 63.969 | -88.78% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.warm.elapsed_us_p99 | 569.924 | 63.969 | -88.78% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.warm.first_row_us_p50 | 566.932 | 62.657 | -88.95% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.warm.first_row_us_p95 | 569.738 | 63.743 | -88.81% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.warm.first_row_us_p99 | 569.738 | 63.743 | -88.81% | lower is better |
| aggregate | aggregate.avg.series_8.window_250.warm.points_per_second | 3511729.1754459897 | 31462123.536028065 | +795.92% | higher is better |
| aggregate | aggregate.avg.series_8.window_5.first.elapsed_us_p50 | 585.744 | 82.993 | -85.83% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.first.elapsed_us_p95 | 585.744 | 82.993 | -85.83% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.first.elapsed_us_p99 | 585.744 | 82.993 | -85.83% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.first.first_row_us_p50 | 50.117 | 5.115 | -89.79% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.first.first_row_us_p95 | 50.117 | 5.115 | -89.79% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.first.first_row_us_p99 | 50.117 | 5.115 | -89.79% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.first.points_per_second | 3414460.9249091754 | 24098417.938862316 | +605.78% | higher is better |
| aggregate | aggregate.avg.series_8.window_5.warm.elapsed_us_p50 | 584.783 | 80.657 | -86.21% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.warm.elapsed_us_p95 | 591.26 | 81.366 | -86.24% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.warm.elapsed_us_p99 | 591.26 | 81.366 | -86.24% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.warm.first_row_us_p50 | 49.859 | 4.659 | -90.66% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.warm.first_row_us_p95 | 49.899 | 4.804 | -90.37% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.warm.first_row_us_p99 | 49.899 | 4.804 | -90.37% | lower is better |
| aggregate | aggregate.avg.series_8.window_5.warm.points_per_second | 3401441.5309208045 | 24722031.65656154 | +626.81% | higher is better |
| aggregate | aggregate.count.series_1.window_1.first.elapsed_us_p50 | 88.672 | 45.347 | -48.86% | lower is better |
| aggregate | aggregate.count.series_1.window_1.first.elapsed_us_p95 | 88.672 | 45.347 | -48.86% | lower is better |
| aggregate | aggregate.count.series_1.window_1.first.elapsed_us_p99 | 88.672 | 45.347 | -48.86% | lower is better |
| aggregate | aggregate.count.series_1.window_1.first.first_row_us_p50 | 13.008 | 31.569 | +142.69% | lower is better |
| aggregate | aggregate.count.series_1.window_1.first.first_row_us_p95 | 13.008 | 31.569 | +142.69% | lower is better |
| aggregate | aggregate.count.series_1.window_1.first.first_row_us_p99 | 13.008 | 31.569 | +142.69% | lower is better |
| aggregate | aggregate.count.series_1.window_1.first.points_per_second | 2819379.285456514 | 5513043.861776964 | +95.54% | higher is better |
| aggregate | aggregate.count.series_1.window_1.warm.elapsed_us_p50 | 76.609 | 13.379 | -82.54% | lower is better |
| aggregate | aggregate.count.series_1.window_1.warm.elapsed_us_p95 | 77.395 | 14.277 | -81.55% | lower is better |
| aggregate | aggregate.count.series_1.window_1.warm.elapsed_us_p99 | 77.395 | 14.277 | -81.55% | lower is better |
| aggregate | aggregate.count.series_1.window_1.warm.first_row_us_p50 | 5.709 | 0.694 | -87.84% | lower is better |
| aggregate | aggregate.count.series_1.window_1.warm.first_row_us_p95 | 6.313 | 1.339 | -78.79% | lower is better |
| aggregate | aggregate.count.series_1.window_1.warm.first_row_us_p99 | 6.313 | 1.339 | -78.79% | lower is better |
| aggregate | aggregate.count.series_1.window_1.warm.points_per_second | 3248504.0638785837 | 18079259.473531965 | +456.54% | higher is better |
| aggregate | aggregate.count.series_1.window_10.first.elapsed_us_p50 | 70.398 | 7.482 | -89.37% | lower is better |
| aggregate | aggregate.count.series_1.window_10.first.elapsed_us_p95 | 70.398 | 7.482 | -89.37% | lower is better |
| aggregate | aggregate.count.series_1.window_10.first.elapsed_us_p99 | 70.398 | 7.482 | -89.37% | lower is better |
| aggregate | aggregate.count.series_1.window_10.first.first_row_us_p50 | 8.117 | 0.918 | -88.69% | lower is better |
| aggregate | aggregate.count.series_1.window_10.first.first_row_us_p95 | 8.117 | 0.918 | -88.69% | lower is better |
| aggregate | aggregate.count.series_1.window_10.first.first_row_us_p99 | 8.117 | 0.918 | -88.69% | lower is better |
| aggregate | aggregate.count.series_1.window_10.first.points_per_second | 3551237.251058269 | 33413525.795241915 | +840.90% | higher is better |
| aggregate | aggregate.count.series_1.window_10.warm.elapsed_us_p50 | 70.146 | 7.175 | -89.77% | lower is better |
| aggregate | aggregate.count.series_1.window_10.warm.elapsed_us_p95 | 70.381 | 7.248 | -89.70% | lower is better |
| aggregate | aggregate.count.series_1.window_10.warm.elapsed_us_p99 | 70.381 | 7.248 | -89.70% | lower is better |
| aggregate | aggregate.count.series_1.window_10.warm.first_row_us_p50 | 7.987 | 0.906 | -88.66% | lower is better |
| aggregate | aggregate.count.series_1.window_10.warm.first_row_us_p95 | 8.006 | 0.94 | -88.26% | lower is better |
| aggregate | aggregate.count.series_1.window_10.warm.first_row_us_p99 | 8.006 | 0.94 | -88.26% | lower is better |
| aggregate | aggregate.count.series_1.window_10.warm.points_per_second | 3558035.1106904726 | 34666851.55654164 | +874.33% | higher is better |
| aggregate | aggregate.count.series_1.window_2.first.elapsed_us_p50 | 73.162 | 10.174 | -86.09% | lower is better |
| aggregate | aggregate.count.series_1.window_2.first.elapsed_us_p95 | 73.162 | 10.174 | -86.09% | lower is better |
| aggregate | aggregate.count.series_1.window_2.first.elapsed_us_p99 | 73.162 | 10.174 | -86.09% | lower is better |
| aggregate | aggregate.count.series_1.window_2.first.first_row_us_p50 | 6.057 | 0.821 | -86.45% | lower is better |
| aggregate | aggregate.count.series_1.window_2.first.first_row_us_p95 | 6.057 | 0.821 | -86.45% | lower is better |
| aggregate | aggregate.count.series_1.window_2.first.first_row_us_p99 | 6.057 | 0.821 | -86.45% | lower is better |
| aggregate | aggregate.count.series_1.window_2.first.points_per_second | 3417074.4375495473 | 24572439.551798705 | +619.11% | higher is better |
| aggregate | aggregate.count.series_1.window_2.warm.elapsed_us_p50 | 72.754 | 9.774 | -86.57% | lower is better |
| aggregate | aggregate.count.series_1.window_2.warm.elapsed_us_p95 | 72.975 | 9.879 | -86.46% | lower is better |
| aggregate | aggregate.count.series_1.window_2.warm.elapsed_us_p99 | 72.975 | 9.879 | -86.46% | lower is better |
| aggregate | aggregate.count.series_1.window_2.warm.first_row_us_p50 | 5.942 | 0.666 | -88.79% | lower is better |
| aggregate | aggregate.count.series_1.window_2.warm.first_row_us_p95 | 5.985 | 0.682 | -88.60% | lower is better |
| aggregate | aggregate.count.series_1.window_2.warm.first_row_us_p99 | 5.985 | 0.682 | -88.60% | lower is better |
| aggregate | aggregate.count.series_1.window_2.warm.points_per_second | 3431026.0826602806 | 25477707.006369427 | +642.57% | higher is better |
| aggregate | aggregate.count.series_1.window_250.first.elapsed_us_p50 | 69.11 | 6.179 | -91.06% | lower is better |
| aggregate | aggregate.count.series_1.window_250.first.elapsed_us_p95 | 69.11 | 6.179 | -91.06% | lower is better |
| aggregate | aggregate.count.series_1.window_250.first.elapsed_us_p99 | 69.11 | 6.179 | -91.06% | lower is better |
| aggregate | aggregate.count.series_1.window_250.first.first_row_us_p50 | 68.995 | 6.066 | -91.21% | lower is better |
| aggregate | aggregate.count.series_1.window_250.first.first_row_us_p95 | 68.995 | 6.066 | -91.21% | lower is better |
| aggregate | aggregate.count.series_1.window_250.first.first_row_us_p99 | 68.995 | 6.066 | -91.21% | lower is better |
| aggregate | aggregate.count.series_1.window_250.first.points_per_second | 3617421.5019534077 | 40459621.29794465 | +1018.47% | higher is better |
| aggregate | aggregate.count.series_1.window_250.warm.elapsed_us_p50 | 68.832 | 6.122 | -91.11% | lower is better |
| aggregate | aggregate.count.series_1.window_250.warm.elapsed_us_p95 | 69.146 | 6.205 | -91.03% | lower is better |
| aggregate | aggregate.count.series_1.window_250.warm.elapsed_us_p99 | 69.146 | 6.205 | -91.03% | lower is better |
| aggregate | aggregate.count.series_1.window_250.warm.first_row_us_p50 | 68.746 | 6.031 | -91.23% | lower is better |
| aggregate | aggregate.count.series_1.window_250.warm.first_row_us_p95 | 69.058 | 6.113 | -91.15% | lower is better |
| aggregate | aggregate.count.series_1.window_250.warm.first_row_us_p99 | 69.058 | 6.113 | -91.15% | lower is better |
| aggregate | aggregate.count.series_1.window_250.warm.points_per_second | 3618259.183141807 | 40726561.86364747 | +1025.58% | higher is better |
| aggregate | aggregate.count.series_1.window_5.first.elapsed_us_p50 | 71.054 | 8.092 | -88.61% | lower is better |
| aggregate | aggregate.count.series_1.window_5.first.elapsed_us_p95 | 71.054 | 8.092 | -88.61% | lower is better |
| aggregate | aggregate.count.series_1.window_5.first.elapsed_us_p99 | 71.054 | 8.092 | -88.61% | lower is better |
| aggregate | aggregate.count.series_1.window_5.first.first_row_us_p50 | 6.83 | 0.84 | -87.70% | lower is better |
| aggregate | aggregate.count.series_1.window_5.first.first_row_us_p95 | 6.83 | 0.84 | -87.70% | lower is better |
| aggregate | aggregate.count.series_1.window_5.first.first_row_us_p99 | 6.83 | 0.84 | -87.70% | lower is better |
| aggregate | aggregate.count.series_1.window_5.first.points_per_second | 3518450.7557632225 | 30894710.825506672 | +778.08% | higher is better |
| aggregate | aggregate.count.series_1.window_5.warm.elapsed_us_p50 | 70.647 | 7.605 | -89.24% | lower is better |
| aggregate | aggregate.count.series_1.window_5.warm.elapsed_us_p95 | 70.648 | 7.74 | -89.04% | lower is better |
| aggregate | aggregate.count.series_1.window_5.warm.elapsed_us_p99 | 70.648 | 7.74 | -89.04% | lower is better |
| aggregate | aggregate.count.series_1.window_5.warm.first_row_us_p50 | 6.714 | 0.762 | -88.65% | lower is better |
| aggregate | aggregate.count.series_1.window_5.warm.first_row_us_p95 | 6.765 | 0.78 | -88.47% | lower is better |
| aggregate | aggregate.count.series_1.window_5.warm.first_row_us_p99 | 6.765 | 0.78 | -88.47% | lower is better |
| aggregate | aggregate.count.series_1.window_5.warm.points_per_second | 3538695.6367882793 | 32583903.551645488 | +820.79% | higher is better |
| aggregate | aggregate.count.series_1000.window_1.first.elapsed_us_p50 | 107116.0 | 71795.6 | -32.97% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.first.elapsed_us_p95 | 107116.0 | 71795.6 | -32.97% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.first.elapsed_us_p99 | 107116.0 | 71795.6 | -32.97% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.first.first_row_us_p50 | 6940.45 | 23034.7 | +231.89% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.first.first_row_us_p95 | 6940.45 | 23034.7 | +231.89% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.first.first_row_us_p99 | 6940.45 | 23034.7 | +231.89% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.first.points_per_second | 2333918.3688711305 | 3482107.5386235365 | +49.20% | higher is better |
| aggregate | aggregate.count.series_1000.window_1.warm.elapsed_us_p50 | 106218.0 | 49946.5 | -52.98% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.warm.elapsed_us_p95 | 106369.0 | 50091.7 | -52.91% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.warm.elapsed_us_p99 | 106369.0 | 50091.7 | -52.91% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.warm.first_row_us_p50 | 6481.57 | 1226.3 | -81.08% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.warm.first_row_us_p95 | 6527.93 | 1236.59 | -81.06% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.warm.first_row_us_p99 | 6527.93 | 1236.59 | -81.06% | lower is better |
| aggregate | aggregate.count.series_1000.window_1.warm.points_per_second | 2351978.248905154 | 4998090.7293413915 | +112.51% | higher is better |
| aggregate | aggregate.count.series_1000.window_10.first.elapsed_us_p50 | 98937.0 | 41181.0 | -58.38% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.first.elapsed_us_p95 | 98937.0 | 41181.0 | -58.38% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.first.elapsed_us_p99 | 98937.0 | 41181.0 | -58.38% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.first.first_row_us_p50 | 9689.89 | 2474.48 | -74.46% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.first.first_row_us_p95 | 9689.89 | 2474.48 | -74.46% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.first.first_row_us_p99 | 9689.89 | 2474.48 | -74.46% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.first.points_per_second | 2526860.5274063293 | 6070760.78774192 | +140.25% | higher is better |
| aggregate | aggregate.count.series_1000.window_10.warm.elapsed_us_p50 | 98845.1 | 41179.2 | -58.34% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.warm.elapsed_us_p95 | 98860.1 | 41277.7 | -58.25% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.warm.elapsed_us_p99 | 98860.1 | 41277.7 | -58.25% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.warm.first_row_us_p50 | 9634.28 | 2488.84 | -74.17% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.warm.first_row_us_p95 | 9672.83 | 2552.01 | -73.62% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.warm.first_row_us_p99 | 9672.83 | 2552.01 | -73.62% | lower is better |
| aggregate | aggregate.count.series_1000.window_10.warm.points_per_second | 2529017.9519810304 | 6067541.444341836 | +139.92% | higher is better |
| aggregate | aggregate.count.series_1000.window_2.first.elapsed_us_p50 | 102409.0 | 45179.4 | -55.88% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.first.elapsed_us_p95 | 102409.0 | 45179.4 | -55.88% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.first.elapsed_us_p99 | 102409.0 | 45179.4 | -55.88% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.first.first_row_us_p50 | 6781.85 | 1305.09 | -80.76% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.first.first_row_us_p95 | 6781.85 | 1305.09 | -80.76% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.first.first_row_us_p99 | 6781.85 | 1305.09 | -80.76% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.first.points_per_second | 2441191.6921364334 | 5533495.354077301 | +126.67% | higher is better |
| aggregate | aggregate.count.series_1000.window_2.warm.elapsed_us_p50 | 102219.0 | 45065.4 | -55.91% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.warm.elapsed_us_p95 | 102328.0 | 45144.2 | -55.88% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.warm.elapsed_us_p99 | 102328.0 | 45144.2 | -55.88% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.warm.first_row_us_p50 | 6803.21 | 1323.87 | -80.54% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.warm.first_row_us_p95 | 6859.41 | 1340.89 | -80.45% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.warm.first_row_us_p99 | 6859.41 | 1340.89 | -80.45% | lower is better |
| aggregate | aggregate.count.series_1000.window_2.warm.points_per_second | 2444425.9754481856 | 5542647.345737039 | +126.75% | higher is better |
| aggregate | aggregate.count.series_1000.window_250.first.elapsed_us_p50 | 97643.8 | 40630.4 | -58.39% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.first.elapsed_us_p95 | 97643.8 | 40630.4 | -58.39% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.first.elapsed_us_p99 | 97643.8 | 40630.4 | -58.39% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.first.first_row_us_p50 | 97636.5 | 40617.4 | -58.40% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.first.first_row_us_p95 | 97636.5 | 40617.4 | -58.40% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.first.first_row_us_p99 | 97636.5 | 40617.4 | -58.40% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.first.points_per_second | 2560326.410893472 | 6153028.274395526 | +140.32% | higher is better |
| aggregate | aggregate.count.series_1000.window_250.warm.elapsed_us_p50 | 97495.2 | 39866.1 | -59.11% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.warm.elapsed_us_p95 | 97743.0 | 40520.5 | -58.54% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.warm.elapsed_us_p99 | 97743.0 | 40520.5 | -58.54% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.warm.first_row_us_p50 | 97488.3 | 39853.0 | -59.12% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.warm.first_row_us_p95 | 97735.9 | 40507.8 | -58.55% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.warm.first_row_us_p99 | 97735.9 | 40507.8 | -58.55% | lower is better |
| aggregate | aggregate.count.series_1000.window_250.warm.points_per_second | 2561546.2722841715 | 6219942.129658425 | +142.82% | higher is better |
| aggregate | aggregate.count.series_1000.window_5.first.elapsed_us_p50 | 99761.0 | 42331.9 | -57.57% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.first.elapsed_us_p95 | 99761.0 | 42331.9 | -57.57% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.first.elapsed_us_p99 | 99761.0 | 42331.9 | -57.57% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.first.first_row_us_p50 | 7891.68 | 1743.92 | -77.90% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.first.first_row_us_p95 | 7891.68 | 1743.92 | -77.90% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.first.first_row_us_p99 | 7891.68 | 1743.92 | -77.90% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.first.points_per_second | 2505989.3144615632 | 5905711.768193726 | +135.66% | higher is better |
| aggregate | aggregate.count.series_1000.window_5.warm.elapsed_us_p50 | 99612.1 | 42308.7 | -57.53% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.warm.elapsed_us_p95 | 99771.1 | 42316.4 | -57.59% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.warm.elapsed_us_p99 | 99771.1 | 42316.4 | -57.59% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.warm.first_row_us_p50 | 7871.53 | 1765.76 | -77.57% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.warm.first_row_us_p95 | 8003.11 | 1787.74 | -77.66% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.warm.first_row_us_p99 | 8003.11 | 1787.74 | -77.66% | lower is better |
| aggregate | aggregate.count.series_1000.window_5.warm.points_per_second | 2507733.851197092 | 5908412.5159084005 | +135.61% | higher is better |
| aggregate | aggregate.count.series_8.window_1.first.elapsed_us_p50 | 662.79 | 308.452 | -53.46% | lower is better |
| aggregate | aggregate.count.series_8.window_1.first.elapsed_us_p95 | 662.79 | 308.452 | -53.46% | lower is better |
| aggregate | aggregate.count.series_8.window_1.first.elapsed_us_p99 | 662.79 | 308.452 | -53.46% | lower is better |
| aggregate | aggregate.count.series_8.window_1.first.first_row_us_p50 | 57.451 | 170.2 | +196.25% | lower is better |
| aggregate | aggregate.count.series_8.window_1.first.first_row_us_p95 | 57.451 | 170.2 | +196.25% | lower is better |
| aggregate | aggregate.count.series_8.window_1.first.first_row_us_p99 | 57.451 | 170.2 | +196.25% | lower is better |
| aggregate | aggregate.count.series_8.window_1.first.points_per_second | 3017547.036014424 | 6483991.02615642 | +114.88% | higher is better |
| aggregate | aggregate.count.series_8.window_1.warm.elapsed_us_p50 | 642.035 | 136.152 | -78.79% | lower is better |
| aggregate | aggregate.count.series_8.window_1.warm.elapsed_us_p95 | 654.535 | 138.433 | -78.85% | lower is better |
| aggregate | aggregate.count.series_8.window_1.warm.elapsed_us_p99 | 654.535 | 138.433 | -78.85% | lower is better |
| aggregate | aggregate.count.series_8.window_1.warm.first_row_us_p50 | 41.885 | 4.007 | -90.43% | lower is better |
| aggregate | aggregate.count.series_8.window_1.warm.first_row_us_p95 | 42.687 | 5.644 | -86.78% | lower is better |
| aggregate | aggregate.count.series_8.window_1.warm.first_row_us_p99 | 42.687 | 5.644 | -86.78% | lower is better |
| aggregate | aggregate.count.series_8.window_1.warm.points_per_second | 3085062.896719807 | 14567438.133911176 | +372.19% | higher is better |
| aggregate | aggregate.count.series_8.window_10.first.elapsed_us_p50 | 575.108 | 72.551 | -87.38% | lower is better |
| aggregate | aggregate.count.series_8.window_10.first.elapsed_us_p95 | 575.108 | 72.551 | -87.38% | lower is better |
| aggregate | aggregate.count.series_8.window_10.first.elapsed_us_p99 | 575.108 | 72.551 | -87.38% | lower is better |
| aggregate | aggregate.count.series_8.window_10.first.first_row_us_p50 | 60.533 | 6.675 | -88.97% | lower is better |
| aggregate | aggregate.count.series_8.window_10.first.first_row_us_p95 | 60.533 | 6.675 | -88.97% | lower is better |
| aggregate | aggregate.count.series_8.window_10.first.first_row_us_p99 | 60.533 | 6.675 | -88.97% | lower is better |
| aggregate | aggregate.count.series_8.window_10.first.points_per_second | 3477607.6841219394 | 27566815.068021115 | +692.69% | higher is better |
| aggregate | aggregate.count.series_8.window_10.warm.elapsed_us_p50 | 574.726 | 69.847 | -87.85% | lower is better |
| aggregate | aggregate.count.series_8.window_10.warm.elapsed_us_p95 | 576.293 | 70.622 | -87.75% | lower is better |
| aggregate | aggregate.count.series_8.window_10.warm.elapsed_us_p99 | 576.293 | 70.622 | -87.75% | lower is better |
| aggregate | aggregate.count.series_8.window_10.warm.first_row_us_p50 | 60.196 | 5.915 | -90.17% | lower is better |
| aggregate | aggregate.count.series_8.window_10.warm.first_row_us_p95 | 60.395 | 5.956 | -90.14% | lower is better |
| aggregate | aggregate.count.series_8.window_10.warm.first_row_us_p99 | 60.395 | 5.956 | -90.14% | lower is better |
| aggregate | aggregate.count.series_8.window_10.warm.points_per_second | 3470688.7321487293 | 28525177.034379974 | +721.89% | higher is better |
| aggregate | aggregate.count.series_8.window_2.first.elapsed_us_p50 | 608.23 | 106.09 | -82.56% | lower is better |
| aggregate | aggregate.count.series_8.window_2.first.elapsed_us_p95 | 608.23 | 106.09 | -82.56% | lower is better |
| aggregate | aggregate.count.series_8.window_2.first.elapsed_us_p99 | 608.23 | 106.09 | -82.56% | lower is better |
| aggregate | aggregate.count.series_8.window_2.first.first_row_us_p50 | 44.147 | 4.459 | -89.90% | lower is better |
| aggregate | aggregate.count.series_8.window_2.first.first_row_us_p95 | 44.147 | 4.459 | -89.90% | lower is better |
| aggregate | aggregate.count.series_8.window_2.first.first_row_us_p99 | 44.147 | 4.459 | -89.90% | lower is better |
| aggregate | aggregate.count.series_8.window_2.first.points_per_second | 3288229.781497131 | 18851918.182675086 | +473.32% | higher is better |
| aggregate | aggregate.count.series_8.window_2.warm.elapsed_us_p50 | 606.548 | 99.704 | -83.56% | lower is better |
| aggregate | aggregate.count.series_8.window_2.warm.elapsed_us_p95 | 613.521 | 104.371 | -82.99% | lower is better |
| aggregate | aggregate.count.series_8.window_2.warm.elapsed_us_p99 | 613.521 | 104.371 | -82.99% | lower is better |
| aggregate | aggregate.count.series_8.window_2.warm.first_row_us_p50 | 43.668 | 3.934 | -90.99% | lower is better |
| aggregate | aggregate.count.series_8.window_2.warm.first_row_us_p95 | 43.723 | 4.097 | -90.63% | lower is better |
| aggregate | aggregate.count.series_8.window_2.warm.first_row_us_p99 | 43.723 | 4.097 | -90.63% | lower is better |
| aggregate | aggregate.count.series_8.window_2.warm.points_per_second | 3279723.5193073223 | 19248629.738170512 | +486.90% | higher is better |
| aggregate | aggregate.count.series_8.window_250.first.elapsed_us_p50 | 569.189 | 64.111 | -88.74% | lower is better |
| aggregate | aggregate.count.series_8.window_250.first.elapsed_us_p95 | 569.189 | 64.111 | -88.74% | lower is better |
| aggregate | aggregate.count.series_8.window_250.first.elapsed_us_p99 | 569.189 | 64.111 | -88.74% | lower is better |
| aggregate | aggregate.count.series_8.window_250.first.first_row_us_p50 | 569.042 | 63.937 | -88.76% | lower is better |
| aggregate | aggregate.count.series_8.window_250.first.first_row_us_p95 | 569.042 | 63.937 | -88.76% | lower is better |
| aggregate | aggregate.count.series_8.window_250.first.first_row_us_p99 | 569.042 | 63.937 | -88.76% | lower is better |
| aggregate | aggregate.count.series_8.window_250.first.points_per_second | 3513771.3483570484 | 31195894.620267972 | +787.82% | higher is better |
| aggregate | aggregate.count.series_8.window_250.warm.elapsed_us_p50 | 566.978 | 63.452 | -88.81% | lower is better |
| aggregate | aggregate.count.series_8.window_250.warm.elapsed_us_p95 | 582.404 | 63.655 | -89.07% | lower is better |
| aggregate | aggregate.count.series_8.window_250.warm.elapsed_us_p99 | 582.404 | 63.655 | -89.07% | lower is better |
| aggregate | aggregate.count.series_8.window_250.warm.first_row_us_p50 | 566.837 | 63.292 | -88.83% | lower is better |
| aggregate | aggregate.count.series_8.window_250.warm.first_row_us_p95 | 582.262 | 63.504 | -89.09% | lower is better |
| aggregate | aggregate.count.series_8.window_250.warm.first_row_us_p99 | 582.262 | 63.504 | -89.09% | lower is better |
| aggregate | aggregate.count.series_8.window_250.warm.points_per_second | 3476314.133650373 | 31469549.277380474 | +805.26% | higher is better |
| aggregate | aggregate.count.series_8.window_5.first.elapsed_us_p50 | 591.04 | 80.951 | -86.30% | lower is better |
| aggregate | aggregate.count.series_8.window_5.first.elapsed_us_p95 | 591.04 | 80.951 | -86.30% | lower is better |
| aggregate | aggregate.count.series_8.window_5.first.elapsed_us_p99 | 591.04 | 80.951 | -86.30% | lower is better |
| aggregate | aggregate.count.series_8.window_5.first.first_row_us_p50 | 50.121 | 5.145 | -89.73% | lower is better |
| aggregate | aggregate.count.series_8.window_5.first.first_row_us_p95 | 50.121 | 5.145 | -89.73% | lower is better |
| aggregate | aggregate.count.series_8.window_5.first.first_row_us_p99 | 50.121 | 5.145 | -89.73% | lower is better |
| aggregate | aggregate.count.series_8.window_5.first.points_per_second | 3383865.728207905 | 24706303.813417997 | +630.12% | higher is better |
| aggregate | aggregate.count.series_8.window_5.warm.elapsed_us_p50 | 582.94 | 78.572 | -86.52% | lower is better |
| aggregate | aggregate.count.series_8.window_5.warm.elapsed_us_p95 | 583.05 | 79.246 | -86.41% | lower is better |
| aggregate | aggregate.count.series_8.window_5.warm.elapsed_us_p99 | 583.05 | 79.246 | -86.41% | lower is better |
| aggregate | aggregate.count.series_8.window_5.warm.first_row_us_p50 | 49.822 | 4.669 | -90.63% | lower is better |
| aggregate | aggregate.count.series_8.window_5.warm.first_row_us_p95 | 49.983 | 4.824 | -90.35% | lower is better |
| aggregate | aggregate.count.series_8.window_5.warm.first_row_us_p99 | 49.983 | 4.824 | -90.35% | lower is better |
| aggregate | aggregate.count.series_8.window_5.warm.points_per_second | 3430870.111546164 | 25345651.319874793 | +638.75% | higher is better |
| aggregate | aggregate.max.series_1.window_1.first.elapsed_us_p50 | 77.548 | 13.995 | -81.95% | lower is better |
| aggregate | aggregate.max.series_1.window_1.first.elapsed_us_p95 | 77.548 | 13.995 | -81.95% | lower is better |
| aggregate | aggregate.max.series_1.window_1.first.elapsed_us_p99 | 77.548 | 13.995 | -81.95% | lower is better |
| aggregate | aggregate.max.series_1.window_1.first.first_row_us_p50 | 5.788 | 0.633 | -89.06% | lower is better |
| aggregate | aggregate.max.series_1.window_1.first.first_row_us_p95 | 5.788 | 0.633 | -89.06% | lower is better |
| aggregate | aggregate.max.series_1.window_1.first.first_row_us_p99 | 5.788 | 0.633 | -89.06% | lower is better |
| aggregate | aggregate.max.series_1.window_1.first.points_per_second | 3223809.7694331254 | 17863522.686673813 | +454.11% | higher is better |
| aggregate | aggregate.max.series_1.window_1.warm.elapsed_us_p50 | 77.371 | 14.04 | -81.85% | lower is better |
| aggregate | aggregate.max.series_1.window_1.warm.elapsed_us_p95 | 77.568 | 14.392 | -81.45% | lower is better |
| aggregate | aggregate.max.series_1.window_1.warm.elapsed_us_p99 | 77.568 | 14.392 | -81.45% | lower is better |
| aggregate | aggregate.max.series_1.window_1.warm.first_row_us_p50 | 5.67 | 0.633 | -88.84% | lower is better |
| aggregate | aggregate.max.series_1.window_1.warm.first_row_us_p95 | 5.74 | 0.663 | -88.45% | lower is better |
| aggregate | aggregate.max.series_1.window_1.warm.first_row_us_p99 | 5.74 | 0.663 | -88.45% | lower is better |
| aggregate | aggregate.max.series_1.window_1.warm.points_per_second | 3226868.195341693 | 17585818.79572313 | +444.98% | higher is better |
| aggregate | aggregate.max.series_1.window_10.first.elapsed_us_p50 | 70.416 | 7.516 | -89.33% | lower is better |
| aggregate | aggregate.max.series_1.window_10.first.elapsed_us_p95 | 70.416 | 7.516 | -89.33% | lower is better |
| aggregate | aggregate.max.series_1.window_10.first.elapsed_us_p99 | 70.416 | 7.516 | -89.33% | lower is better |
| aggregate | aggregate.max.series_1.window_10.first.first_row_us_p50 | 8.035 | 0.959 | -88.06% | lower is better |
| aggregate | aggregate.max.series_1.window_10.first.first_row_us_p95 | 8.035 | 0.959 | -88.06% | lower is better |
| aggregate | aggregate.max.series_1.window_10.first.first_row_us_p99 | 8.035 | 0.959 | -88.06% | lower is better |
| aggregate | aggregate.max.series_1.window_10.first.points_per_second | 3550329.4705748693 | 33262373.60298031 | +836.88% | higher is better |
| aggregate | aggregate.max.series_1.window_10.warm.elapsed_us_p50 | 70.232 | 7.371 | -89.50% | lower is better |
| aggregate | aggregate.max.series_1.window_10.warm.elapsed_us_p95 | 70.373 | 7.528 | -89.30% | lower is better |
| aggregate | aggregate.max.series_1.window_10.warm.elapsed_us_p99 | 70.373 | 7.528 | -89.30% | lower is better |
| aggregate | aggregate.max.series_1.window_10.warm.first_row_us_p50 | 8.001 | 0.91 | -88.63% | lower is better |
| aggregate | aggregate.max.series_1.window_10.warm.first_row_us_p95 | 8.015 | 0.955 | -88.08% | lower is better |
| aggregate | aggregate.max.series_1.window_10.warm.first_row_us_p99 | 8.015 | 0.955 | -88.08% | lower is better |
| aggregate | aggregate.max.series_1.window_10.warm.points_per_second | 3556946.7169381804 | 33476164.970540974 | +841.15% | higher is better |
| aggregate | aggregate.max.series_1.window_2.first.elapsed_us_p50 | 73.412 | 10.166 | -86.15% | lower is better |
| aggregate | aggregate.max.series_1.window_2.first.elapsed_us_p95 | 73.412 | 10.166 | -86.15% | lower is better |
| aggregate | aggregate.max.series_1.window_2.first.elapsed_us_p99 | 73.412 | 10.166 | -86.15% | lower is better |
| aggregate | aggregate.max.series_1.window_2.first.first_row_us_p50 | 5.992 | 0.686 | -88.55% | lower is better |
| aggregate | aggregate.max.series_1.window_2.first.first_row_us_p95 | 5.992 | 0.686 | -88.55% | lower is better |
| aggregate | aggregate.max.series_1.window_2.first.first_row_us_p99 | 5.992 | 0.686 | -88.55% | lower is better |
| aggregate | aggregate.max.series_1.window_2.first.points_per_second | 3405437.803083964 | 24591776.509935077 | +622.13% | higher is better |
| aggregate | aggregate.max.series_1.window_2.warm.elapsed_us_p50 | 73.044 | 10.061 | -86.23% | lower is better |
| aggregate | aggregate.max.series_1.window_2.warm.elapsed_us_p95 | 73.585 | 10.152 | -86.20% | lower is better |
| aggregate | aggregate.max.series_1.window_2.warm.elapsed_us_p99 | 73.585 | 10.152 | -86.20% | lower is better |
| aggregate | aggregate.max.series_1.window_2.warm.first_row_us_p50 | 5.951 | 0.679 | -88.59% | lower is better |
| aggregate | aggregate.max.series_1.window_2.warm.first_row_us_p95 | 5.98 | 0.699 | -88.31% | lower is better |
| aggregate | aggregate.max.series_1.window_2.warm.first_row_us_p99 | 5.98 | 0.699 | -88.31% | lower is better |
| aggregate | aggregate.max.series_1.window_2.warm.points_per_second | 3409966.650526158 | 24736555.68198684 | +625.42% | higher is better |
| aggregate | aggregate.max.series_1.window_250.first.elapsed_us_p50 | 69.071 | 6.241 | -90.96% | lower is better |
| aggregate | aggregate.max.series_1.window_250.first.elapsed_us_p95 | 69.071 | 6.241 | -90.96% | lower is better |
| aggregate | aggregate.max.series_1.window_250.first.elapsed_us_p99 | 69.071 | 6.241 | -90.96% | lower is better |
| aggregate | aggregate.max.series_1.window_250.first.first_row_us_p50 | 68.934 | 6.125 | -91.11% | lower is better |
| aggregate | aggregate.max.series_1.window_250.first.first_row_us_p95 | 68.934 | 6.125 | -91.11% | lower is better |
| aggregate | aggregate.max.series_1.window_250.first.first_row_us_p99 | 68.934 | 6.125 | -91.11% | lower is better |
| aggregate | aggregate.max.series_1.window_250.first.points_per_second | 3619464.029766472 | 40057683.063611604 | +1006.73% | higher is better |
| aggregate | aggregate.max.series_1.window_250.warm.elapsed_us_p50 | 68.888 | 6.159 | -91.06% | lower is better |
| aggregate | aggregate.max.series_1.window_250.warm.elapsed_us_p95 | 69.052 | 6.255 | -90.94% | lower is better |
| aggregate | aggregate.max.series_1.window_250.warm.elapsed_us_p99 | 69.052 | 6.255 | -90.94% | lower is better |
| aggregate | aggregate.max.series_1.window_250.warm.first_row_us_p50 | 68.799 | 6.069 | -91.18% | lower is better |
| aggregate | aggregate.max.series_1.window_250.warm.first_row_us_p95 | 68.963 | 6.166 | -91.06% | lower is better |
| aggregate | aggregate.max.series_1.window_250.warm.first_row_us_p99 | 68.963 | 6.166 | -91.06% | lower is better |
| aggregate | aggregate.max.series_1.window_250.warm.points_per_second | 3625500.319044028 | 40167095.11568123 | +1007.90% | higher is better |
| aggregate | aggregate.max.series_1.window_5.first.elapsed_us_p50 | 71.087 | 8.089 | -88.62% | lower is better |
| aggregate | aggregate.max.series_1.window_5.first.elapsed_us_p95 | 71.087 | 8.089 | -88.62% | lower is better |
| aggregate | aggregate.max.series_1.window_5.first.elapsed_us_p99 | 71.087 | 8.089 | -88.62% | lower is better |
| aggregate | aggregate.max.series_1.window_5.first.first_row_us_p50 | 6.766 | 0.831 | -87.72% | lower is better |
| aggregate | aggregate.max.series_1.window_5.first.first_row_us_p95 | 6.766 | 0.831 | -87.72% | lower is better |
| aggregate | aggregate.max.series_1.window_5.first.first_row_us_p99 | 6.766 | 0.831 | -87.72% | lower is better |
| aggregate | aggregate.max.series_1.window_5.first.points_per_second | 3516817.420906776 | 30906168.87130671 | +778.81% | higher is better |
| aggregate | aggregate.max.series_1.window_5.warm.elapsed_us_p50 | 70.913 | 7.787 | -89.02% | lower is better |
| aggregate | aggregate.max.series_1.window_5.warm.elapsed_us_p95 | 70.931 | 7.864 | -88.91% | lower is better |
| aggregate | aggregate.max.series_1.window_5.warm.elapsed_us_p99 | 70.931 | 7.864 | -88.91% | lower is better |
| aggregate | aggregate.max.series_1.window_5.warm.first_row_us_p50 | 6.725 | 0.762 | -88.67% | lower is better |
| aggregate | aggregate.max.series_1.window_5.warm.first_row_us_p95 | 6.812 | 0.78 | -88.55% | lower is better |
| aggregate | aggregate.max.series_1.window_5.warm.first_row_us_p99 | 6.812 | 0.78 | -88.55% | lower is better |
| aggregate | aggregate.max.series_1.window_5.warm.points_per_second | 3524552.0294370586 | 31942758.57663068 | +806.29% | higher is better |
| aggregate | aggregate.max.series_1000.window_1.first.elapsed_us_p50 | 107306.0 | 50781.8 | -52.68% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.first.elapsed_us_p95 | 107306.0 | 50781.8 | -52.68% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.first.elapsed_us_p99 | 107306.0 | 50781.8 | -52.68% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.first.first_row_us_p50 | 6489.43 | 1189.37 | -81.67% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.first.first_row_us_p95 | 6489.43 | 1189.37 | -81.67% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.first.first_row_us_p99 | 6489.43 | 1189.37 | -81.67% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.first.points_per_second | 2329785.846085028 | 4923023.602944362 | +111.31% | higher is better |
| aggregate | aggregate.max.series_1000.window_1.warm.elapsed_us_p50 | 106796.0 | 50458.7 | -52.75% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.warm.elapsed_us_p95 | 107003.0 | 50592.6 | -52.72% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.warm.elapsed_us_p99 | 107003.0 | 50592.6 | -52.72% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.warm.first_row_us_p50 | 6430.86 | 1189.06 | -81.51% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.warm.first_row_us_p95 | 6452.07 | 1229.69 | -80.94% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.warm.first_row_us_p99 | 6452.07 | 1229.69 | -80.94% | lower is better |
| aggregate | aggregate.max.series_1000.window_1.warm.points_per_second | 2338645.176076595 | 4947981.8666360555 | +111.57% | higher is better |
| aggregate | aggregate.max.series_1000.window_10.first.elapsed_us_p50 | 98961.5 | 41796.4 | -57.76% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.first.elapsed_us_p95 | 98961.5 | 41796.4 | -57.76% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.first.elapsed_us_p99 | 98961.5 | 41796.4 | -57.76% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.first.first_row_us_p50 | 9701.15 | 2507.1 | -74.16% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.first.first_row_us_p95 | 9701.15 | 2507.1 | -74.16% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.first.first_row_us_p99 | 9701.15 | 2507.1 | -74.16% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.first.points_per_second | 2526234.9499552855 | 5981376.386483046 | +136.77% | higher is better |
| aggregate | aggregate.max.series_1000.window_10.warm.elapsed_us_p50 | 99071.1 | 41692.1 | -57.92% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.warm.elapsed_us_p95 | 99076.1 | 41816.6 | -57.79% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.warm.elapsed_us_p99 | 99076.1 | 41816.6 | -57.79% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.warm.first_row_us_p50 | 9631.94 | 2501.74 | -74.03% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.warm.first_row_us_p95 | 9708.28 | 2531.09 | -73.93% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.warm.first_row_us_p99 | 9708.28 | 2531.09 | -73.93% | lower is better |
| aggregate | aggregate.max.series_1000.window_10.warm.points_per_second | 2523376.560456065 | 5987400.115197578 | +137.28% | higher is better |
| aggregate | aggregate.max.series_1000.window_2.first.elapsed_us_p50 | 102775.0 | 45869.3 | -55.37% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.first.elapsed_us_p95 | 102775.0 | 45869.3 | -55.37% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.first.elapsed_us_p99 | 102775.0 | 45869.3 | -55.37% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.first.first_row_us_p50 | 6851.98 | 1362.31 | -80.12% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.first.first_row_us_p95 | 6851.98 | 1362.31 | -80.12% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.first.first_row_us_p99 | 6851.98 | 1362.31 | -80.12% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.first.points_per_second | 2432498.1756263683 | 5450268.480225336 | +124.06% | higher is better |
| aggregate | aggregate.max.series_1000.window_2.warm.elapsed_us_p50 | 102580.0 | 45800.0 | -55.35% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.warm.elapsed_us_p95 | 102630.0 | 46028.8 | -55.15% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.warm.elapsed_us_p99 | 102630.0 | 46028.8 | -55.15% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.warm.first_row_us_p50 | 6778.89 | 1345.53 | -80.15% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.warm.first_row_us_p95 | 6813.75 | 1369.22 | -79.91% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.warm.first_row_us_p99 | 6813.75 | 1369.22 | -79.91% | lower is better |
| aggregate | aggregate.max.series_1000.window_2.warm.points_per_second | 2436825.3039939567 | 5444914.885090516 | +123.44% | higher is better |
| aggregate | aggregate.max.series_1000.window_250.first.elapsed_us_p50 | 98006.3 | 40676.2 | -58.50% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.first.elapsed_us_p95 | 98006.3 | 40676.2 | -58.50% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.first.elapsed_us_p99 | 98006.3 | 40676.2 | -58.50% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.first.first_row_us_p50 | 97996.4 | 40661.6 | -58.51% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.first.first_row_us_p95 | 97996.4 | 40661.6 | -58.51% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.first.first_row_us_p99 | 97996.4 | 40661.6 | -58.51% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.first.points_per_second | 2550856.4245359735 | 6146100.176515997 | +140.94% | higher is better |
| aggregate | aggregate.max.series_1000.window_250.warm.elapsed_us_p50 | 98003.4 | 40381.4 | -58.80% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.warm.elapsed_us_p95 | 98077.9 | 40552.6 | -58.65% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.warm.elapsed_us_p99 | 98077.9 | 40552.6 | -58.65% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.warm.first_row_us_p50 | 97994.7 | 40365.9 | -58.81% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.warm.first_row_us_p95 | 98068.4 | 40538.0 | -58.66% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.warm.first_row_us_p99 | 98068.4 | 40538.0 | -58.66% | lower is better |
| aggregate | aggregate.max.series_1000.window_250.warm.points_per_second | 2549962.6940457863 | 6177873.328885265 | +142.27% | higher is better |
| aggregate | aggregate.max.series_1000.window_5.first.elapsed_us_p50 | 100422.0 | 42755.4 | -57.42% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.first.elapsed_us_p95 | 100422.0 | 42755.4 | -57.42% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.first.elapsed_us_p99 | 100422.0 | 42755.4 | -57.42% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.first.first_row_us_p50 | 7914.85 | 1762.33 | -77.73% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.first.first_row_us_p95 | 7914.85 | 1762.33 | -77.73% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.first.first_row_us_p99 | 7914.85 | 1762.33 | -77.73% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.first.points_per_second | 2489494.333910896 | 5847214.620843215 | +134.88% | higher is better |
| aggregate | aggregate.max.series_1000.window_5.warm.elapsed_us_p50 | 100049.0 | 42662.8 | -57.36% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.warm.elapsed_us_p95 | 100095.0 | 42728.6 | -57.31% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.warm.elapsed_us_p99 | 100095.0 | 42728.6 | -57.31% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.warm.first_row_us_p50 | 7851.61 | 1756.32 | -77.63% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.warm.first_row_us_p95 | 7884.84 | 1771.68 | -77.53% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.warm.first_row_us_p99 | 7884.84 | 1771.68 | -77.53% | lower is better |
| aggregate | aggregate.max.series_1000.window_5.warm.points_per_second | 2498588.2976118494 | 5855390.589684675 | +134.35% | higher is better |
| aggregate | aggregate.max.series_8.window_1.first.elapsed_us_p50 | 646.973 | 140.142 | -78.34% | lower is better |
| aggregate | aggregate.max.series_8.window_1.first.elapsed_us_p95 | 646.973 | 140.142 | -78.34% | lower is better |
| aggregate | aggregate.max.series_8.window_1.first.elapsed_us_p99 | 646.973 | 140.142 | -78.34% | lower is better |
| aggregate | aggregate.max.series_8.window_1.first.first_row_us_p50 | 41.502 | 3.615 | -91.29% | lower is better |
| aggregate | aggregate.max.series_8.window_1.first.first_row_us_p95 | 41.502 | 3.615 | -91.29% | lower is better |
| aggregate | aggregate.max.series_8.window_1.first.first_row_us_p99 | 41.502 | 3.615 | -91.29% | lower is better |
| aggregate | aggregate.max.series_8.window_1.first.points_per_second | 3091319.1122349775 | 14271239.17169728 | +361.66% | higher is better |
| aggregate | aggregate.max.series_8.window_1.warm.elapsed_us_p50 | 646.803 | 140.671 | -78.25% | lower is better |
| aggregate | aggregate.max.series_8.window_1.warm.elapsed_us_p95 | 654.779 | 141.31 | -78.42% | lower is better |
| aggregate | aggregate.max.series_8.window_1.warm.elapsed_us_p99 | 654.779 | 141.31 | -78.42% | lower is better |
| aggregate | aggregate.max.series_8.window_1.warm.first_row_us_p50 | 41.488 | 3.651 | -91.20% | lower is better |
| aggregate | aggregate.max.series_8.window_1.warm.first_row_us_p95 | 41.595 | 3.677 | -91.16% | lower is better |
| aggregate | aggregate.max.series_8.window_1.warm.first_row_us_p99 | 41.595 | 3.677 | -91.16% | lower is better |
| aggregate | aggregate.max.series_8.window_1.warm.points_per_second | 3066739.1439351016 | 14185352.913848806 | +362.55% | higher is better |
| aggregate | aggregate.max.series_8.window_10.first.elapsed_us_p50 | 577.522 | 73.397 | -87.29% | lower is better |
| aggregate | aggregate.max.series_8.window_10.first.elapsed_us_p95 | 577.522 | 73.397 | -87.29% | lower is better |
| aggregate | aggregate.max.series_8.window_10.first.elapsed_us_p99 | 577.522 | 73.397 | -87.29% | lower is better |
| aggregate | aggregate.max.series_8.window_10.first.first_row_us_p50 | 60.473 | 6.451 | -89.33% | lower is better |
| aggregate | aggregate.max.series_8.window_10.first.first_row_us_p95 | 60.473 | 6.451 | -89.33% | lower is better |
| aggregate | aggregate.max.series_8.window_10.first.first_row_us_p99 | 60.473 | 6.451 | -89.33% | lower is better |
| aggregate | aggregate.max.series_8.window_10.first.points_per_second | 3463071.5366687328 | 27249070.125481967 | +686.85% | higher is better |
| aggregate | aggregate.max.series_8.window_10.warm.elapsed_us_p50 | 576.474 | 71.932 | -87.52% | lower is better |
| aggregate | aggregate.max.series_8.window_10.warm.elapsed_us_p95 | 592.36 | 73.515 | -87.59% | lower is better |
| aggregate | aggregate.max.series_8.window_10.warm.elapsed_us_p99 | 592.36 | 73.515 | -87.59% | lower is better |
| aggregate | aggregate.max.series_8.window_10.warm.first_row_us_p50 | 60.243 | 5.967 | -90.10% | lower is better |
| aggregate | aggregate.max.series_8.window_10.warm.first_row_us_p95 | 60.346 | 6.035 | -90.00% | lower is better |
| aggregate | aggregate.max.series_8.window_10.warm.first_row_us_p99 | 60.346 | 6.035 | -90.00% | lower is better |
| aggregate | aggregate.max.series_8.window_10.warm.points_per_second | 3422383.7587356344 | 27594199.699223224 | +706.29% | higher is better |
| aggregate | aggregate.max.series_8.window_2.first.elapsed_us_p50 | 611.487 | 108.334 | -82.28% | lower is better |
| aggregate | aggregate.max.series_8.window_2.first.elapsed_us_p95 | 611.487 | 108.334 | -82.28% | lower is better |
| aggregate | aggregate.max.series_8.window_2.first.elapsed_us_p99 | 611.487 | 108.334 | -82.28% | lower is better |
| aggregate | aggregate.max.series_8.window_2.first.first_row_us_p50 | 43.931 | 4.223 | -90.39% | lower is better |
| aggregate | aggregate.max.series_8.window_2.first.first_row_us_p95 | 43.931 | 4.223 | -90.39% | lower is better |
| aggregate | aggregate.max.series_8.window_2.first.first_row_us_p99 | 43.931 | 4.223 | -90.39% | lower is better |
| aggregate | aggregate.max.series_8.window_2.first.points_per_second | 3270715.4853660013 | 18461424.852770135 | +464.45% | higher is better |
| aggregate | aggregate.max.series_8.window_2.warm.elapsed_us_p50 | 609.889 | 102.984 | -83.11% | lower is better |
| aggregate | aggregate.max.series_8.window_2.warm.elapsed_us_p95 | 615.619 | 104.58 | -83.01% | lower is better |
| aggregate | aggregate.max.series_8.window_2.warm.elapsed_us_p99 | 615.619 | 104.58 | -83.01% | lower is better |
| aggregate | aggregate.max.series_8.window_2.warm.first_row_us_p50 | 43.678 | 3.952 | -90.95% | lower is better |
| aggregate | aggregate.max.series_8.window_2.warm.first_row_us_p95 | 43.836 | 4.043 | -90.78% | lower is better |
| aggregate | aggregate.max.series_8.window_2.warm.first_row_us_p99 | 43.836 | 4.043 | -90.78% | lower is better |
| aggregate | aggregate.max.series_8.window_2.warm.points_per_second | 3264916.997647627 | 19271164.55647415 | +490.25% | higher is better |
| aggregate | aggregate.max.series_8.window_250.first.elapsed_us_p50 | 581.772 | 64.904 | -88.84% | lower is better |
| aggregate | aggregate.max.series_8.window_250.first.elapsed_us_p95 | 581.772 | 64.904 | -88.84% | lower is better |
| aggregate | aggregate.max.series_8.window_250.first.elapsed_us_p99 | 581.772 | 64.904 | -88.84% | lower is better |
| aggregate | aggregate.max.series_8.window_250.first.first_row_us_p50 | 581.588 | 64.58 | -88.90% | lower is better |
| aggregate | aggregate.max.series_8.window_250.first.first_row_us_p95 | 581.588 | 64.58 | -88.90% | lower is better |
| aggregate | aggregate.max.series_8.window_250.first.first_row_us_p99 | 581.588 | 64.58 | -88.90% | lower is better |
| aggregate | aggregate.max.series_8.window_250.first.points_per_second | 3437772.873221812 | 30814741.772463948 | +796.36% | higher is better |
| aggregate | aggregate.max.series_8.window_250.warm.elapsed_us_p50 | 567.929 | 63.781 | -88.77% | lower is better |
| aggregate | aggregate.max.series_8.window_250.warm.elapsed_us_p95 | 578.695 | 64.673 | -88.82% | lower is better |
| aggregate | aggregate.max.series_8.window_250.warm.elapsed_us_p99 | 578.695 | 64.673 | -88.82% | lower is better |
| aggregate | aggregate.max.series_8.window_250.warm.first_row_us_p50 | 567.762 | 63.538 | -88.81% | lower is better |
| aggregate | aggregate.max.series_8.window_250.warm.first_row_us_p95 | 578.526 | 64.477 | -88.85% | lower is better |
| aggregate | aggregate.max.series_8.window_250.warm.first_row_us_p99 | 578.526 | 64.477 | -88.85% | lower is better |
| aggregate | aggregate.max.series_8.window_250.warm.points_per_second | 3488870.0683731306 | 31139551.90184813 | +792.54% | higher is better |
| aggregate | aggregate.max.series_8.window_5.first.elapsed_us_p50 | 587.118 | 82.995 | -85.86% | lower is better |
| aggregate | aggregate.max.series_8.window_5.first.elapsed_us_p95 | 587.118 | 82.995 | -85.86% | lower is better |
| aggregate | aggregate.max.series_8.window_5.first.elapsed_us_p99 | 587.118 | 82.995 | -85.86% | lower is better |
| aggregate | aggregate.max.series_8.window_5.first.first_row_us_p50 | 50.149 | 5.155 | -89.72% | lower is better |
| aggregate | aggregate.max.series_8.window_5.first.first_row_us_p95 | 50.149 | 5.155 | -89.72% | lower is better |
| aggregate | aggregate.max.series_8.window_5.first.first_row_us_p99 | 50.149 | 5.155 | -89.72% | lower is better |
| aggregate | aggregate.max.series_8.window_5.first.points_per_second | 3406470.2495920747 | 24097837.219109584 | +607.41% | higher is better |
| aggregate | aggregate.max.series_8.window_5.warm.elapsed_us_p50 | 585.535 | 81.28 | -86.12% | lower is better |
| aggregate | aggregate.max.series_8.window_5.warm.elapsed_us_p95 | 586.156 | 83.597 | -85.74% | lower is better |
| aggregate | aggregate.max.series_8.window_5.warm.elapsed_us_p99 | 586.156 | 83.597 | -85.74% | lower is better |
| aggregate | aggregate.max.series_8.window_5.warm.first_row_us_p50 | 49.879 | 4.707 | -90.56% | lower is better |
| aggregate | aggregate.max.series_8.window_5.warm.first_row_us_p95 | 50.007 | 4.795 | -90.41% | lower is better |
| aggregate | aggregate.max.series_8.window_5.warm.first_row_us_p99 | 50.007 | 4.795 | -90.41% | lower is better |
| aggregate | aggregate.max.series_8.window_5.warm.points_per_second | 3412369.498194004 | 23932033.026205577 | +601.33% | higher is better |
| aggregate | aggregate.min.series_1.window_1.first.elapsed_us_p50 | 77.16 | 13.703 | -82.24% | lower is better |
| aggregate | aggregate.min.series_1.window_1.first.elapsed_us_p95 | 77.16 | 13.703 | -82.24% | lower is better |
| aggregate | aggregate.min.series_1.window_1.first.elapsed_us_p99 | 77.16 | 13.703 | -82.24% | lower is better |
| aggregate | aggregate.min.series_1.window_1.first.first_row_us_p50 | 5.74 | 0.66 | -88.50% | lower is better |
| aggregate | aggregate.min.series_1.window_1.first.first_row_us_p95 | 5.74 | 0.66 | -88.50% | lower is better |
| aggregate | aggregate.min.series_1.window_1.first.first_row_us_p99 | 5.74 | 0.66 | -88.50% | lower is better |
| aggregate | aggregate.min.series_1.window_1.first.points_per_second | 3240020.736132711 | 18244180.10654601 | +463.09% | higher is better |
| aggregate | aggregate.min.series_1.window_1.warm.elapsed_us_p50 | 77.009 | 13.701 | -82.21% | lower is better |
| aggregate | aggregate.min.series_1.window_1.warm.elapsed_us_p95 | 77.144 | 14.087 | -81.74% | lower is better |
| aggregate | aggregate.min.series_1.window_1.warm.elapsed_us_p99 | 77.144 | 14.087 | -81.74% | lower is better |
| aggregate | aggregate.min.series_1.window_1.warm.first_row_us_p50 | 5.67 | 0.633 | -88.84% | lower is better |
| aggregate | aggregate.min.series_1.window_1.warm.first_row_us_p95 | 5.818 | 0.658 | -88.69% | lower is better |
| aggregate | aggregate.min.series_1.window_1.warm.first_row_us_p99 | 5.818 | 0.658 | -88.69% | lower is better |
| aggregate | aggregate.min.series_1.window_1.warm.points_per_second | 3241322.978386858 | 17993378.43673528 | +455.12% | higher is better |
| aggregate | aggregate.min.series_1.window_10.first.elapsed_us_p50 | 70.893 | 7.618 | -89.25% | lower is better |
| aggregate | aggregate.min.series_1.window_10.first.elapsed_us_p95 | 70.893 | 7.618 | -89.25% | lower is better |
| aggregate | aggregate.min.series_1.window_10.first.elapsed_us_p99 | 70.893 | 7.618 | -89.25% | lower is better |
| aggregate | aggregate.min.series_1.window_10.first.first_row_us_p50 | 8.099 | 0.945 | -88.33% | lower is better |
| aggregate | aggregate.min.series_1.window_10.first.first_row_us_p95 | 8.099 | 0.945 | -88.33% | lower is better |
| aggregate | aggregate.min.series_1.window_10.first.first_row_us_p99 | 8.099 | 0.945 | -88.33% | lower is better |
| aggregate | aggregate.min.series_1.window_10.first.points_per_second | 3526441.2565415483 | 32817012.339196637 | +830.60% | higher is better |
| aggregate | aggregate.min.series_1.window_10.warm.elapsed_us_p50 | 70.286 | 7.298 | -89.62% | lower is better |
| aggregate | aggregate.min.series_1.window_10.warm.elapsed_us_p95 | 70.306 | 7.435 | -89.42% | lower is better |
| aggregate | aggregate.min.series_1.window_10.warm.elapsed_us_p99 | 70.306 | 7.435 | -89.42% | lower is better |
| aggregate | aggregate.min.series_1.window_10.warm.first_row_us_p50 | 8.001 | 0.929 | -88.39% | lower is better |
| aggregate | aggregate.min.series_1.window_10.warm.first_row_us_p95 | 8.045 | 0.956 | -88.12% | lower is better |
| aggregate | aggregate.min.series_1.window_10.warm.first_row_us_p99 | 8.045 | 0.956 | -88.12% | lower is better |
| aggregate | aggregate.min.series_1.window_10.warm.points_per_second | 3556390.121770798 | 33847820.200379096 | +851.75% | higher is better |
| aggregate | aggregate.min.series_1.window_2.first.elapsed_us_p50 | 73.251 | 10.209 | -86.06% | lower is better |
| aggregate | aggregate.min.series_1.window_2.first.elapsed_us_p95 | 73.251 | 10.209 | -86.06% | lower is better |
| aggregate | aggregate.min.series_1.window_2.first.elapsed_us_p99 | 73.251 | 10.209 | -86.06% | lower is better |
| aggregate | aggregate.min.series_1.window_2.first.first_row_us_p50 | 6.007 | 0.695 | -88.43% | lower is better |
| aggregate | aggregate.min.series_1.window_2.first.first_row_us_p95 | 6.007 | 0.695 | -88.43% | lower is better |
| aggregate | aggregate.min.series_1.window_2.first.first_row_us_p99 | 6.007 | 0.695 | -88.43% | lower is better |
| aggregate | aggregate.min.series_1.window_2.first.points_per_second | 3412922.690475215 | 24488196.689195808 | +617.51% | higher is better |
| aggregate | aggregate.min.series_1.window_2.warm.elapsed_us_p50 | 73.111 | 10.025 | -86.29% | lower is better |
| aggregate | aggregate.min.series_1.window_2.warm.elapsed_us_p95 | 73.297 | 10.031 | -86.31% | lower is better |
| aggregate | aggregate.min.series_1.window_2.warm.elapsed_us_p99 | 73.297 | 10.031 | -86.31% | lower is better |
| aggregate | aggregate.min.series_1.window_2.warm.first_row_us_p50 | 5.963 | 0.681 | -88.58% | lower is better |
| aggregate | aggregate.min.series_1.window_2.warm.first_row_us_p95 | 6.078 | 0.686 | -88.71% | lower is better |
| aggregate | aggregate.min.series_1.window_2.warm.first_row_us_p99 | 6.078 | 0.686 | -88.71% | lower is better |
| aggregate | aggregate.min.series_1.window_2.warm.points_per_second | 3413621.716095909 | 24930195.452732347 | +630.32% | higher is better |
| aggregate | aggregate.min.series_1.window_250.first.elapsed_us_p50 | 69.07 | 6.356 | -90.80% | lower is better |
| aggregate | aggregate.min.series_1.window_250.first.elapsed_us_p95 | 69.07 | 6.356 | -90.80% | lower is better |
| aggregate | aggregate.min.series_1.window_250.first.elapsed_us_p99 | 69.07 | 6.356 | -90.80% | lower is better |
| aggregate | aggregate.min.series_1.window_250.first.first_row_us_p50 | 68.94 | 6.247 | -90.94% | lower is better |
| aggregate | aggregate.min.series_1.window_250.first.first_row_us_p95 | 68.94 | 6.247 | -90.94% | lower is better |
| aggregate | aggregate.min.series_1.window_250.first.first_row_us_p99 | 68.94 | 6.247 | -90.94% | lower is better |
| aggregate | aggregate.min.series_1.window_250.first.points_per_second | 3619516.4326046044 | 39332913.78225299 | +986.69% | higher is better |
| aggregate | aggregate.min.series_1.window_250.warm.elapsed_us_p50 | 68.943 | 6.2 | -91.01% | lower is better |
| aggregate | aggregate.min.series_1.window_250.warm.elapsed_us_p95 | 69.097 | 6.419 | -90.71% | lower is better |
| aggregate | aggregate.min.series_1.window_250.warm.elapsed_us_p99 | 69.097 | 6.419 | -90.71% | lower is better |
| aggregate | aggregate.min.series_1.window_250.warm.first_row_us_p50 | 68.854 | 6.096 | -91.15% | lower is better |
| aggregate | aggregate.min.series_1.window_250.warm.first_row_us_p95 | 69.006 | 6.312 | -90.85% | lower is better |
| aggregate | aggregate.min.series_1.window_250.warm.first_row_us_p99 | 69.006 | 6.312 | -90.85% | lower is better |
| aggregate | aggregate.min.series_1.window_250.warm.points_per_second | 3622138.5105766444 | 39888312.72437176 | +1001.24% | higher is better |
| aggregate | aggregate.min.series_1.window_5.first.elapsed_us_p50 | 71.076 | 7.982 | -88.77% | lower is better |
| aggregate | aggregate.min.series_1.window_5.first.elapsed_us_p95 | 71.076 | 7.982 | -88.77% | lower is better |
| aggregate | aggregate.min.series_1.window_5.first.elapsed_us_p99 | 71.076 | 7.982 | -88.77% | lower is better |
| aggregate | aggregate.min.series_1.window_5.first.first_row_us_p50 | 6.764 | 0.822 | -87.85% | lower is better |
| aggregate | aggregate.min.series_1.window_5.first.first_row_us_p95 | 6.764 | 0.822 | -87.85% | lower is better |
| aggregate | aggregate.min.series_1.window_5.first.first_row_us_p99 | 6.764 | 0.822 | -87.85% | lower is better |
| aggregate | aggregate.min.series_1.window_5.first.points_per_second | 3517361.697338061 | 31320471.05988474 | +790.45% | higher is better |
| aggregate | aggregate.min.series_1.window_5.warm.elapsed_us_p50 | 70.824 | 7.626 | -89.23% | lower is better |
| aggregate | aggregate.min.series_1.window_5.warm.elapsed_us_p95 | 70.879 | 7.867 | -88.90% | lower is better |
| aggregate | aggregate.min.series_1.window_5.warm.elapsed_us_p99 | 70.879 | 7.867 | -88.90% | lower is better |
| aggregate | aggregate.min.series_1.window_5.warm.first_row_us_p50 | 6.689 | 0.749 | -88.80% | lower is better |
| aggregate | aggregate.min.series_1.window_5.warm.first_row_us_p95 | 6.764 | 0.795 | -88.25% | lower is better |
| aggregate | aggregate.min.series_1.window_5.warm.first_row_us_p99 | 6.764 | 0.795 | -88.25% | lower is better |
| aggregate | aggregate.min.series_1.window_5.warm.points_per_second | 3528307.611970842 | 32272639.25643839 | +814.68% | higher is better |
| aggregate | aggregate.min.series_1000.window_1.first.elapsed_us_p50 | 106862.0 | 50252.8 | -52.97% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.first.elapsed_us_p95 | 106862.0 | 50252.8 | -52.97% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.first.elapsed_us_p99 | 106862.0 | 50252.8 | -52.97% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.first.first_row_us_p50 | 6518.27 | 1196.18 | -81.65% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.first.first_row_us_p95 | 6518.27 | 1196.18 | -81.65% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.first.first_row_us_p99 | 6518.27 | 1196.18 | -81.65% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.first.points_per_second | 2339465.8531564074 | 4974847.172694854 | +112.65% | higher is better |
| aggregate | aggregate.min.series_1000.window_1.warm.elapsed_us_p50 | 106801.0 | 50280.0 | -52.92% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.warm.elapsed_us_p95 | 106880.0 | 50445.5 | -52.80% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.warm.elapsed_us_p99 | 106880.0 | 50445.5 | -52.80% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.warm.first_row_us_p50 | 6533.03 | 1186.12 | -81.84% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.warm.first_row_us_p95 | 6555.29 | 1220.41 | -81.38% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.warm.first_row_us_p99 | 6555.29 | 1220.41 | -81.38% | lower is better |
| aggregate | aggregate.min.series_1000.window_1.warm.points_per_second | 2340484.29300991 | 4963986.279541924 | +112.09% | higher is better |
| aggregate | aggregate.min.series_1000.window_10.first.elapsed_us_p50 | 99073.1 | 41672.9 | -57.94% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.first.elapsed_us_p95 | 99073.1 | 41672.9 | -57.94% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.first.elapsed_us_p99 | 99073.1 | 41672.9 | -57.94% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.first.first_row_us_p50 | 9628.81 | 2552.91 | -73.49% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.first.first_row_us_p95 | 9628.81 | 2552.91 | -73.49% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.first.first_row_us_p99 | 9628.81 | 2552.91 | -73.49% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.first.points_per_second | 2523389.2953788666 | 5999102.534260875 | +137.74% | higher is better |
| aggregate | aggregate.min.series_1000.window_10.warm.elapsed_us_p50 | 98812.5 | 41457.2 | -58.04% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.warm.elapsed_us_p95 | 99018.3 | 41729.8 | -57.86% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.warm.elapsed_us_p99 | 99018.3 | 41729.8 | -57.86% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.warm.first_row_us_p50 | 9611.63 | 2466.01 | -74.34% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.warm.first_row_us_p95 | 9677.17 | 2489.59 | -74.27% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.warm.first_row_us_p99 | 9677.17 | 2489.59 | -74.27% | lower is better |
| aggregate | aggregate.min.series_1000.window_10.warm.points_per_second | 2527412.31395718 | 6010554.533761285 | +137.81% | higher is better |
| aggregate | aggregate.min.series_1000.window_2.first.elapsed_us_p50 | 102885.0 | 45694.4 | -55.59% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.first.elapsed_us_p95 | 102885.0 | 45694.4 | -55.59% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.first.elapsed_us_p99 | 102885.0 | 45694.4 | -55.59% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.first.first_row_us_p50 | 6884.44 | 1350.06 | -80.39% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.first.first_row_us_p95 | 6884.44 | 1350.06 | -80.39% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.first.first_row_us_p99 | 6884.44 | 1350.06 | -80.39% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.first.points_per_second | 2429897.4583272585 | 5471129.941524563 | +125.16% | higher is better |
| aggregate | aggregate.min.series_1000.window_2.warm.elapsed_us_p50 | 102648.0 | 45561.9 | -55.61% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.warm.elapsed_us_p95 | 102698.0 | 45915.6 | -55.29% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.warm.elapsed_us_p99 | 102698.0 | 45915.6 | -55.29% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.warm.first_row_us_p50 | 6787.26 | 1346.22 | -80.17% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.warm.first_row_us_p95 | 6832.86 | 1358.68 | -80.12% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.warm.first_row_us_p99 | 6832.86 | 1358.68 | -80.12% | lower is better |
| aggregate | aggregate.min.series_1000.window_2.warm.points_per_second | 2434914.7292861803 | 5465824.929627504 | +124.48% | higher is better |
| aggregate | aggregate.min.series_1000.window_250.first.elapsed_us_p50 | 98039.1 | 40312.9 | -58.88% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.first.elapsed_us_p95 | 98039.1 | 40312.9 | -58.88% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.first.elapsed_us_p99 | 98039.1 | 40312.9 | -58.88% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.first.first_row_us_p50 | 98030.9 | 40298.6 | -58.89% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.first.first_row_us_p95 | 98030.9 | 40298.6 | -58.89% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.first.first_row_us_p99 | 98030.9 | 40298.6 | -58.89% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.first.points_per_second | 2550003.0090035503 | 6201488.853443935 | +143.20% | higher is better |
| aggregate | aggregate.min.series_1000.window_250.warm.elapsed_us_p50 | 97901.9 | 40344.9 | -58.79% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.warm.elapsed_us_p95 | 98024.8 | 40406.4 | -58.78% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.warm.elapsed_us_p99 | 98024.8 | 40406.4 | -58.78% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.warm.first_row_us_p50 | 97893.8 | 40330.4 | -58.80% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.warm.first_row_us_p95 | 98016.3 | 40391.8 | -58.79% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.warm.first_row_us_p99 | 98016.3 | 40391.8 | -58.79% | lower is better |
| aggregate | aggregate.min.series_1000.window_250.warm.points_per_second | 2551974.794655348 | 6191850.78134965 | +142.63% | higher is better |
| aggregate | aggregate.min.series_1000.window_5.first.elapsed_us_p50 | 100057.0 | 42306.1 | -57.72% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.first.elapsed_us_p95 | 100057.0 | 42306.1 | -57.72% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.first.elapsed_us_p99 | 100057.0 | 42306.1 | -57.72% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.first.first_row_us_p50 | 7879.74 | 1759.04 | -77.68% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.first.first_row_us_p95 | 7879.74 | 1759.04 | -77.68% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.first.first_row_us_p99 | 7879.74 | 1759.04 | -77.68% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.first.points_per_second | 2498575.811787281 | 5909313.314155642 | +136.51% | higher is better |
| aggregate | aggregate.min.series_1000.window_5.warm.elapsed_us_p50 | 100235.0 | 42257.0 | -57.84% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.warm.elapsed_us_p95 | 100351.0 | 42559.7 | -57.59% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.warm.elapsed_us_p99 | 100351.0 | 42559.7 | -57.59% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.warm.first_row_us_p50 | 7893.88 | 1732.48 | -78.05% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.warm.first_row_us_p95 | 7945.85 | 1765.33 | -77.78% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.warm.first_row_us_p99 | 7945.85 | 1765.33 | -77.78% | lower is better |
| aggregate | aggregate.min.series_1000.window_5.warm.points_per_second | 2492696.3995493203 | 5895065.476492248 | +136.49% | higher is better |
| aggregate | aggregate.min.series_8.window_1.first.elapsed_us_p50 | 646.742 | 139.245 | -78.47% | lower is better |
| aggregate | aggregate.min.series_8.window_1.first.elapsed_us_p95 | 646.742 | 139.245 | -78.47% | lower is better |
| aggregate | aggregate.min.series_8.window_1.first.elapsed_us_p99 | 646.742 | 139.245 | -78.47% | lower is better |
| aggregate | aggregate.min.series_8.window_1.first.first_row_us_p50 | 41.576 | 3.592 | -91.36% | lower is better |
| aggregate | aggregate.min.series_8.window_1.first.first_row_us_p95 | 41.576 | 3.592 | -91.36% | lower is better |
| aggregate | aggregate.min.series_8.window_1.first.first_row_us_p99 | 41.576 | 3.592 | -91.36% | lower is better |
| aggregate | aggregate.min.series_8.window_1.first.points_per_second | 3092423.2537858994 | 14363172.824877014 | +364.46% | higher is better |
| aggregate | aggregate.min.series_8.window_1.warm.elapsed_us_p50 | 646.176 | 137.814 | -78.67% | lower is better |
| aggregate | aggregate.min.series_8.window_1.warm.elapsed_us_p95 | 651.251 | 143.933 | -77.90% | lower is better |
| aggregate | aggregate.min.series_8.window_1.warm.elapsed_us_p99 | 651.251 | 143.933 | -77.90% | lower is better |
| aggregate | aggregate.min.series_8.window_1.warm.first_row_us_p50 | 41.452 | 3.599 | -91.32% | lower is better |
| aggregate | aggregate.min.series_8.window_1.warm.first_row_us_p95 | 41.581 | 3.722 | -91.05% | lower is better |
| aggregate | aggregate.min.series_8.window_1.warm.first_row_us_p99 | 41.581 | 3.722 | -91.05% | lower is better |
| aggregate | aggregate.min.series_8.window_1.warm.points_per_second | 3081512.1596469823 | 14160845.968938185 | +359.54% | higher is better |
| aggregate | aggregate.min.series_8.window_10.first.elapsed_us_p50 | 578.505 | 73.531 | -87.29% | lower is better |
| aggregate | aggregate.min.series_8.window_10.first.elapsed_us_p95 | 578.505 | 73.531 | -87.29% | lower is better |
| aggregate | aggregate.min.series_8.window_10.first.elapsed_us_p99 | 578.505 | 73.531 | -87.29% | lower is better |
| aggregate | aggregate.min.series_8.window_10.first.first_row_us_p50 | 60.467 | 6.476 | -89.29% | lower is better |
| aggregate | aggregate.min.series_8.window_10.first.first_row_us_p95 | 60.467 | 6.476 | -89.29% | lower is better |
| aggregate | aggregate.min.series_8.window_10.first.first_row_us_p99 | 60.467 | 6.476 | -89.29% | lower is better |
| aggregate | aggregate.min.series_8.window_10.first.points_per_second | 3457187.0597488354 | 27199412.492690157 | +686.75% | higher is better |
| aggregate | aggregate.min.series_8.window_10.warm.elapsed_us_p50 | 576.856 | 71.959 | -87.53% | lower is better |
| aggregate | aggregate.min.series_8.window_10.warm.elapsed_us_p95 | 582.879 | 71.991 | -87.65% | lower is better |
| aggregate | aggregate.min.series_8.window_10.warm.elapsed_us_p99 | 582.879 | 71.991 | -87.65% | lower is better |
| aggregate | aggregate.min.series_8.window_10.warm.first_row_us_p50 | 60.359 | 5.939 | -90.16% | lower is better |
| aggregate | aggregate.min.series_8.window_10.warm.first_row_us_p95 | 60.439 | 5.952 | -90.15% | lower is better |
| aggregate | aggregate.min.series_8.window_10.warm.first_row_us_p99 | 60.439 | 5.952 | -90.15% | lower is better |
| aggregate | aggregate.min.series_8.window_10.warm.points_per_second | 3449063.794746213 | 27787426.189649187 | +705.65% | higher is better |
| aggregate | aggregate.min.series_8.window_2.first.elapsed_us_p50 | 610.444 | 106.867 | -82.49% | lower is better |
| aggregate | aggregate.min.series_8.window_2.first.elapsed_us_p95 | 610.444 | 106.867 | -82.49% | lower is better |
| aggregate | aggregate.min.series_8.window_2.first.elapsed_us_p99 | 610.444 | 106.867 | -82.49% | lower is better |
| aggregate | aggregate.min.series_8.window_2.first.first_row_us_p50 | 43.895 | 4.232 | -90.36% | lower is better |
| aggregate | aggregate.min.series_8.window_2.first.first_row_us_p95 | 43.895 | 4.232 | -90.36% | lower is better |
| aggregate | aggregate.min.series_8.window_2.first.first_row_us_p99 | 43.895 | 4.232 | -90.36% | lower is better |
| aggregate | aggregate.min.series_8.window_2.first.points_per_second | 3276303.8050992396 | 18714851.17014607 | +471.22% | higher is better |
| aggregate | aggregate.min.series_8.window_2.warm.elapsed_us_p50 | 608.44 | 101.593 | -83.30% | lower is better |
| aggregate | aggregate.min.series_8.window_2.warm.elapsed_us_p95 | 624.545 | 102.974 | -83.51% | lower is better |
| aggregate | aggregate.min.series_8.window_2.warm.elapsed_us_p99 | 624.545 | 102.974 | -83.51% | lower is better |
| aggregate | aggregate.min.series_8.window_2.warm.first_row_us_p50 | 43.582 | 3.925 | -90.99% | lower is better |
| aggregate | aggregate.min.series_8.window_2.warm.first_row_us_p95 | 43.673 | 4.005 | -90.83% | lower is better |
| aggregate | aggregate.min.series_8.window_2.warm.first_row_us_p99 | 43.673 | 4.005 | -90.83% | lower is better |
| aggregate | aggregate.min.series_8.window_2.warm.points_per_second | 3245259.6897369474 | 19553495.920651913 | +502.52% | higher is better |
| aggregate | aggregate.min.series_8.window_250.first.elapsed_us_p50 | 569.401 | 65.157 | -88.56% | lower is better |
| aggregate | aggregate.min.series_8.window_250.first.elapsed_us_p95 | 569.401 | 65.157 | -88.56% | lower is better |
| aggregate | aggregate.min.series_8.window_250.first.elapsed_us_p99 | 569.401 | 65.157 | -88.56% | lower is better |
| aggregate | aggregate.min.series_8.window_250.first.first_row_us_p50 | 569.233 | 64.94 | -88.59% | lower is better |
| aggregate | aggregate.min.series_8.window_250.first.first_row_us_p95 | 569.233 | 64.94 | -88.59% | lower is better |
| aggregate | aggregate.min.series_8.window_250.first.first_row_us_p99 | 569.233 | 64.94 | -88.59% | lower is better |
| aggregate | aggregate.min.series_8.window_250.first.points_per_second | 3512463.0971845854 | 30695090.32030327 | +773.89% | higher is better |
| aggregate | aggregate.min.series_8.window_250.warm.elapsed_us_p50 | 568.521 | 64.111 | -88.72% | lower is better |
| aggregate | aggregate.min.series_8.window_250.warm.elapsed_us_p95 | 569.739 | 64.198 | -88.73% | lower is better |
| aggregate | aggregate.min.series_8.window_250.warm.elapsed_us_p99 | 569.739 | 64.198 | -88.73% | lower is better |
| aggregate | aggregate.min.series_8.window_250.warm.first_row_us_p50 | 568.358 | 63.961 | -88.75% | lower is better |
| aggregate | aggregate.min.series_8.window_250.warm.first_row_us_p95 | 569.591 | 64.0 | -88.76% | lower is better |
| aggregate | aggregate.min.series_8.window_250.warm.first_row_us_p99 | 569.591 | 64.0 | -88.76% | lower is better |
| aggregate | aggregate.min.series_8.window_250.warm.points_per_second | 3510570.3272553654 | 31174742.223850235 | +788.03% | higher is better |
| aggregate | aggregate.min.series_8.window_5.first.elapsed_us_p50 | 586.605 | 82.302 | -85.97% | lower is better |
| aggregate | aggregate.min.series_8.window_5.first.elapsed_us_p95 | 586.605 | 82.302 | -85.97% | lower is better |
| aggregate | aggregate.min.series_8.window_5.first.elapsed_us_p99 | 586.605 | 82.302 | -85.97% | lower is better |
| aggregate | aggregate.min.series_8.window_5.first.first_row_us_p50 | 50.176 | 5.135 | -89.77% | lower is better |
| aggregate | aggregate.min.series_8.window_5.first.first_row_us_p95 | 50.176 | 5.135 | -89.77% | lower is better |
| aggregate | aggregate.min.series_8.window_5.first.first_row_us_p99 | 50.176 | 5.135 | -89.77% | lower is better |
| aggregate | aggregate.min.series_8.window_5.first.points_per_second | 3409449.288703642 | 24300746.03290321 | +612.75% | higher is better |
| aggregate | aggregate.min.series_8.window_5.warm.elapsed_us_p50 | 585.247 | 80.355 | -86.27% | lower is better |
| aggregate | aggregate.min.series_8.window_5.warm.elapsed_us_p95 | 591.54 | 80.795 | -86.34% | lower is better |
| aggregate | aggregate.min.series_8.window_5.warm.elapsed_us_p99 | 591.54 | 80.795 | -86.34% | lower is better |
| aggregate | aggregate.min.series_8.window_5.warm.first_row_us_p50 | 49.793 | 4.718 | -90.52% | lower is better |
| aggregate | aggregate.min.series_8.window_5.warm.first_row_us_p95 | 50.047 | 4.889 | -90.23% | lower is better |
| aggregate | aggregate.min.series_8.window_5.warm.first_row_us_p99 | 50.047 | 4.889 | -90.23% | lower is better |
| aggregate | aggregate.min.series_8.window_5.warm.points_per_second | 3399085.815869822 | 24821594.787465096 | +630.24% | higher is better |
| aggregate | aggregate.sum.series_1.window_1.first.elapsed_us_p50 | 77.698 | 15.435 | -80.13% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.first.elapsed_us_p95 | 77.698 | 15.435 | -80.13% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.first.elapsed_us_p99 | 77.698 | 15.435 | -80.13% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.first.first_row_us_p50 | 5.687 | 0.639 | -88.76% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.first.first_row_us_p95 | 5.687 | 0.639 | -88.76% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.first.first_row_us_p99 | 5.687 | 0.639 | -88.76% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.first.points_per_second | 3217586.0382506633 | 16196954.972465176 | +403.39% | higher is better |
| aggregate | aggregate.sum.series_1.window_1.warm.elapsed_us_p50 | 77.3 | 14.85 | -80.79% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.warm.elapsed_us_p95 | 77.474 | 14.985 | -80.66% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.warm.elapsed_us_p99 | 77.474 | 14.985 | -80.66% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.warm.first_row_us_p50 | 5.7 | 0.647 | -88.65% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.warm.first_row_us_p95 | 5.902 | 0.655 | -88.90% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.warm.first_row_us_p99 | 5.902 | 0.655 | -88.90% | lower is better |
| aggregate | aggregate.sum.series_1.window_1.warm.points_per_second | 3230516.7534598834 | 16776271.641390417 | +419.31% | higher is better |
| aggregate | aggregate.sum.series_1.window_10.first.elapsed_us_p50 | 70.569 | 7.518 | -89.35% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.first.elapsed_us_p95 | 70.569 | 7.518 | -89.35% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.first.elapsed_us_p99 | 70.569 | 7.518 | -89.35% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.first.first_row_us_p50 | 8.067 | 0.941 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.first.first_row_us_p95 | 8.067 | 0.941 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.first.first_row_us_p99 | 8.067 | 0.941 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.first.points_per_second | 3542632.0338959033 | 33253524.873636607 | +838.67% | higher is better |
| aggregate | aggregate.sum.series_1.window_10.warm.elapsed_us_p50 | 70.378 | 7.208 | -89.76% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.warm.elapsed_us_p95 | 70.404 | 7.317 | -89.61% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.warm.elapsed_us_p99 | 70.404 | 7.317 | -89.61% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.warm.first_row_us_p50 | 7.989 | 0.908 | -88.63% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.warm.first_row_us_p95 | 8.042 | 0.923 | -88.52% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.warm.first_row_us_p99 | 8.042 | 0.923 | -88.52% | lower is better |
| aggregate | aggregate.sum.series_1.window_10.warm.points_per_second | 3550985.0432509985 | 34425778.022583306 | +869.47% | higher is better |
| aggregate | aggregate.sum.series_1.window_2.first.elapsed_us_p50 | 73.557 | 10.692 | -85.46% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.first.elapsed_us_p95 | 73.557 | 10.692 | -85.46% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.first.elapsed_us_p99 | 73.557 | 10.692 | -85.46% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.first.first_row_us_p50 | 6.102 | 0.703 | -88.48% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.first.first_row_us_p95 | 6.102 | 0.703 | -88.48% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.first.first_row_us_p99 | 6.102 | 0.703 | -88.48% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.first.points_per_second | 3398724.7984556193 | 23381967.82641227 | +587.96% | higher is better |
| aggregate | aggregate.sum.series_1.window_2.warm.elapsed_us_p50 | 73.353 | 10.533 | -85.64% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.warm.elapsed_us_p95 | 73.384 | 10.59 | -85.57% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.warm.elapsed_us_p99 | 73.384 | 10.59 | -85.57% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.warm.first_row_us_p50 | 5.937 | 0.663 | -88.83% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.warm.first_row_us_p95 | 6.043 | 0.69 | -88.58% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.warm.first_row_us_p99 | 6.043 | 0.69 | -88.58% | lower is better |
| aggregate | aggregate.sum.series_1.window_2.warm.points_per_second | 3407456.878633201 | 23670880.0833215 | +594.68% | higher is better |
| aggregate | aggregate.sum.series_1.window_250.first.elapsed_us_p50 | 69.051 | 6.093 | -91.18% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.first.elapsed_us_p95 | 69.051 | 6.093 | -91.18% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.first.elapsed_us_p99 | 69.051 | 6.093 | -91.18% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.first.first_row_us_p50 | 68.926 | 5.981 | -91.32% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.first.first_row_us_p95 | 68.926 | 5.981 | -91.32% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.first.first_row_us_p99 | 68.926 | 5.981 | -91.32% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.first.points_per_second | 3620512.374911297 | 41030690.95683572 | +1033.28% | higher is better |
| aggregate | aggregate.sum.series_1.window_250.warm.elapsed_us_p50 | 68.96 | 5.994 | -91.31% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.warm.elapsed_us_p95 | 69.07 | 6.118 | -91.14% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.warm.elapsed_us_p99 | 69.07 | 6.118 | -91.14% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.warm.first_row_us_p50 | 68.867 | 5.902 | -91.43% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.warm.first_row_us_p95 | 68.977 | 6.025 | -91.27% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.warm.first_row_us_p99 | 68.977 | 6.025 | -91.27% | lower is better |
| aggregate | aggregate.sum.series_1.window_250.warm.points_per_second | 3622400.9273346383 | 41281373.84412153 | +1039.61% | higher is better |
| aggregate | aggregate.sum.series_1.window_5.first.elapsed_us_p50 | 71.082 | 8.291 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.first.elapsed_us_p95 | 71.082 | 8.291 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.first.elapsed_us_p99 | 71.082 | 8.291 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.first.first_row_us_p50 | 6.82 | 0.81 | -88.12% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.first.first_row_us_p95 | 6.82 | 0.81 | -88.12% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.first.first_row_us_p99 | 6.82 | 0.81 | -88.12% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.first.points_per_second | 3517064.798401846 | 30153178.144976478 | +757.34% | higher is better |
| aggregate | aggregate.sum.series_1.window_5.warm.elapsed_us_p50 | 70.727 | 7.867 | -88.88% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.warm.elapsed_us_p95 | 71.06 | 8.011 | -88.73% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.warm.elapsed_us_p99 | 71.06 | 8.011 | -88.73% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.warm.first_row_us_p50 | 6.742 | 0.774 | -88.52% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.warm.first_row_us_p95 | 6.844 | 0.798 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.warm.first_row_us_p99 | 6.844 | 0.798 | -88.34% | lower is better |
| aggregate | aggregate.sum.series_1.window_5.warm.points_per_second | 3524875.0431797197 | 31490112.10479909 | +793.37% | higher is better |
| aggregate | aggregate.sum.series_1000.window_1.first.elapsed_us_p50 | 107051.0 | 50795.3 | -52.55% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.first.elapsed_us_p95 | 107051.0 | 50795.3 | -52.55% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.first.elapsed_us_p99 | 107051.0 | 50795.3 | -52.55% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.first.first_row_us_p50 | 6514.39 | 1255.76 | -80.72% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.first.first_row_us_p95 | 6514.39 | 1255.76 | -80.72% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.first.first_row_us_p99 | 6514.39 | 1255.76 | -80.72% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.first.points_per_second | 2335335.494297111 | 4921715.198059663 | +110.75% | higher is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.elapsed_us_p50 | 106872.0 | 50373.1 | -52.87% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.elapsed_us_p95 | 107385.0 | 50698.3 | -52.79% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.elapsed_us_p99 | 107385.0 | 50698.3 | -52.79% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.first_row_us_p50 | 6451.09 | 1186.65 | -81.61% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.first_row_us_p95 | 6488.68 | 1201.98 | -81.48% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.first_row_us_p99 | 6488.68 | 1201.98 | -81.48% | lower is better |
| aggregate | aggregate.sum.series_1000.window_1.warm.points_per_second | 2332579.1327470783 | 4946997.864875722 | +112.08% | higher is better |
| aggregate | aggregate.sum.series_1000.window_10.first.elapsed_us_p50 | 98900.9 | 41411.2 | -58.13% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.first.elapsed_us_p95 | 98900.9 | 41411.2 | -58.13% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.first.elapsed_us_p99 | 98900.9 | 41411.2 | -58.13% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.first.first_row_us_p50 | 9650.18 | 2467.17 | -74.43% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.first.first_row_us_p95 | 9650.18 | 2467.17 | -74.43% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.first.first_row_us_p99 | 9650.18 | 2467.17 | -74.43% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.first.points_per_second | 2527782.861429977 | 6037014.141101925 | +138.83% | higher is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.elapsed_us_p50 | 98815.6 | 41373.3 | -58.13% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.elapsed_us_p95 | 99319.2 | 41479.3 | -58.24% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.elapsed_us_p99 | 99319.2 | 41479.3 | -58.24% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.first_row_us_p50 | 9584.14 | 2513.83 | -73.77% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.first_row_us_p95 | 9696.23 | 2546.65 | -73.74% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.first_row_us_p99 | 9696.23 | 2546.65 | -73.74% | lower is better |
| aggregate | aggregate.sum.series_1000.window_10.warm.points_per_second | 2524490.0782490945 | 6035374.537237658 | +139.07% | higher is better |
| aggregate | aggregate.sum.series_1000.window_2.first.elapsed_us_p50 | 102578.0 | 45379.3 | -55.76% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.first.elapsed_us_p95 | 102578.0 | 45379.3 | -55.76% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.first.elapsed_us_p99 | 102578.0 | 45379.3 | -55.76% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.first.first_row_us_p50 | 6787.46 | 1351.91 | -80.08% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.first.first_row_us_p95 | 6787.46 | 1351.91 | -80.08% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.first.first_row_us_p99 | 6787.46 | 1351.91 | -80.08% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.first.points_per_second | 2437169.763497046 | 5509119.796911808 | +126.05% | higher is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.elapsed_us_p50 | 102542.0 | 45342.2 | -55.78% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.elapsed_us_p95 | 102689.0 | 45545.4 | -55.65% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.elapsed_us_p99 | 102689.0 | 45545.4 | -55.65% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.first_row_us_p50 | 6779.38 | 1333.73 | -80.33% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.first_row_us_p95 | 6799.89 | 1381.93 | -79.68% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.first_row_us_p99 | 6799.89 | 1381.93 | -79.68% | lower is better |
| aggregate | aggregate.sum.series_1000.window_2.warm.points_per_second | 2436279.1196261775 | 5501300.507439959 | +125.81% | higher is better |
| aggregate | aggregate.sum.series_1000.window_250.first.elapsed_us_p50 | 97944.9 | 40014.4 | -59.15% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.first.elapsed_us_p95 | 97944.9 | 40014.4 | -59.15% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.first.elapsed_us_p99 | 97944.9 | 40014.4 | -59.15% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.first.first_row_us_p50 | 97935.3 | 39999.1 | -59.16% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.first.first_row_us_p95 | 97935.3 | 39999.1 | -59.16% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.first.first_row_us_p99 | 97935.3 | 39999.1 | -59.16% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.first.points_per_second | 2552455.5132528595 | 6247750.809708505 | +144.77% | higher is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.elapsed_us_p50 | 97813.2 | 39952.2 | -59.15% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.elapsed_us_p95 | 97894.2 | 40214.3 | -58.92% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.elapsed_us_p99 | 97894.2 | 40214.3 | -58.92% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.first_row_us_p50 | 97804.2 | 39937.4 | -59.17% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.first_row_us_p95 | 97885.1 | 40198.2 | -58.93% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.first_row_us_p99 | 97885.1 | 40198.2 | -58.93% | lower is better |
| aggregate | aggregate.sum.series_1000.window_250.warm.points_per_second | 2554834.410962488 | 6242571.340105274 | +144.34% | higher is better |
| aggregate | aggregate.sum.series_1000.window_5.first.elapsed_us_p50 | 99802.1 | 42474.5 | -57.44% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.first.elapsed_us_p95 | 99802.1 | 42474.5 | -57.44% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.first.elapsed_us_p99 | 99802.1 | 42474.5 | -57.44% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.first.first_row_us_p50 | 7829.07 | 1775.08 | -77.33% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.first.first_row_us_p95 | 7829.07 | 1775.08 | -77.33% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.first.first_row_us_p99 | 7829.07 | 1775.08 | -77.33% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.first.points_per_second | 2504957.310517514 | 5885884.471859586 | +134.97% | higher is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.elapsed_us_p50 | 99900.6 | 42346.2 | -57.61% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.elapsed_us_p95 | 100037.0 | 42509.1 | -57.51% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.elapsed_us_p99 | 100037.0 | 42509.1 | -57.51% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.first_row_us_p50 | 7856.67 | 1750.1 | -77.72% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.first_row_us_p95 | 7939.57 | 1778.32 | -77.60% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.first_row_us_p99 | 7939.57 | 1778.32 | -77.60% | lower is better |
| aggregate | aggregate.sum.series_1000.window_5.warm.points_per_second | 2500780.243435952 | 5900951.351376869 | +135.96% | higher is better |
| aggregate | aggregate.sum.series_8.window_1.first.elapsed_us_p50 | 652.127 | 143.108 | -78.06% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.first.elapsed_us_p95 | 652.127 | 143.108 | -78.06% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.first.elapsed_us_p99 | 652.127 | 143.108 | -78.06% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.first.first_row_us_p50 | 41.528 | 3.723 | -91.03% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.first.first_row_us_p95 | 41.528 | 3.723 | -91.03% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.first.first_row_us_p99 | 41.528 | 3.723 | -91.03% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.first.points_per_second | 3066887.2780915378 | 13975459.093831232 | +355.69% | higher is better |
| aggregate | aggregate.sum.series_8.window_1.warm.elapsed_us_p50 | 649.182 | 142.434 | -78.06% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.warm.elapsed_us_p95 | 659.101 | 148.413 | -77.48% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.warm.elapsed_us_p99 | 659.101 | 148.413 | -77.48% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.warm.first_row_us_p50 | 41.592 | 3.662 | -91.20% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.warm.first_row_us_p95 | 41.777 | 3.728 | -91.08% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.warm.first_row_us_p99 | 41.777 | 3.728 | -91.08% | lower is better |
| aggregate | aggregate.sum.series_8.window_1.warm.points_per_second | 3058372.8691742774 | 13530380.778741067 | +342.40% | higher is better |
| aggregate | aggregate.sum.series_8.window_10.first.elapsed_us_p50 | 577.043 | 75.22 | -86.96% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.first.elapsed_us_p95 | 577.043 | 75.22 | -86.96% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.first.elapsed_us_p99 | 577.043 | 75.22 | -86.96% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.first.first_row_us_p50 | 60.3 | 6.242 | -89.65% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.first.first_row_us_p95 | 60.3 | 6.242 | -89.65% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.first.first_row_us_p99 | 60.3 | 6.242 | -89.65% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.first.points_per_second | 3465946.2119807363 | 26588673.225206062 | +667.14% | higher is better |
| aggregate | aggregate.sum.series_8.window_10.warm.elapsed_us_p50 | 575.602 | 71.247 | -87.62% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.warm.elapsed_us_p95 | 589.221 | 71.866 | -87.80% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.warm.elapsed_us_p99 | 589.221 | 71.866 | -87.80% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.warm.first_row_us_p50 | 60.188 | 5.909 | -90.18% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.warm.first_row_us_p95 | 60.41 | 5.984 | -90.09% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.warm.first_row_us_p99 | 60.41 | 5.984 | -90.09% | lower is better |
| aggregate | aggregate.sum.series_8.window_10.warm.points_per_second | 3434169.1242439467 | 28050097.47408872 | +716.79% | higher is better |
| aggregate | aggregate.sum.series_8.window_2.first.elapsed_us_p50 | 612.523 | 109.304 | -82.16% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.first.elapsed_us_p95 | 612.523 | 109.304 | -82.16% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.first.elapsed_us_p99 | 612.523 | 109.304 | -82.16% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.first.first_row_us_p50 | 43.969 | 4.241 | -90.35% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.first.first_row_us_p95 | 43.969 | 4.241 | -90.35% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.first.first_row_us_p99 | 43.969 | 4.241 | -90.35% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.first.points_per_second | 3265183.5114763035 | 18297592.036887944 | +460.38% | higher is better |
| aggregate | aggregate.sum.series_8.window_2.warm.elapsed_us_p50 | 610.428 | 103.718 | -83.01% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.warm.elapsed_us_p95 | 610.912 | 104.192 | -82.94% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.warm.elapsed_us_p99 | 610.912 | 104.192 | -82.94% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.warm.first_row_us_p50 | 43.587 | 3.99 | -90.85% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.warm.first_row_us_p95 | 43.688 | 4.069 | -90.69% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.warm.first_row_us_p99 | 43.688 | 4.069 | -90.69% | lower is better |
| aggregate | aggregate.sum.series_8.window_2.warm.points_per_second | 3274603.322739992 | 19239093.8386802 | +487.52% | higher is better |
| aggregate | aggregate.sum.series_8.window_250.first.elapsed_us_p50 | 567.804 | 64.072 | -88.72% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.first.elapsed_us_p95 | 567.804 | 64.072 | -88.72% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.first.elapsed_us_p99 | 567.804 | 64.072 | -88.72% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.first.first_row_us_p50 | 567.602 | 63.858 | -88.75% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.first.first_row_us_p95 | 567.602 | 63.858 | -88.75% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.first.first_row_us_p99 | 567.602 | 63.858 | -88.75% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.first.points_per_second | 3522342.216680404 | 31214883.25633662 | +786.20% | higher is better |
| aggregate | aggregate.sum.series_8.window_250.warm.elapsed_us_p50 | 567.253 | 62.724 | -88.94% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.warm.elapsed_us_p95 | 572.55 | 62.838 | -89.02% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.warm.elapsed_us_p99 | 572.55 | 62.838 | -89.02% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.warm.first_row_us_p50 | 567.083 | 62.551 | -88.97% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.warm.first_row_us_p95 | 572.378 | 62.671 | -89.05% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.warm.first_row_us_p99 | 572.378 | 62.671 | -89.05% | lower is better |
| aggregate | aggregate.sum.series_8.window_250.warm.points_per_second | 3509378.3750349847 | 31856771.953297973 | +807.76% | higher is better |
| aggregate | aggregate.sum.series_8.window_5.first.elapsed_us_p50 | 585.902 | 84.196 | -85.63% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.first.elapsed_us_p95 | 585.902 | 84.196 | -85.63% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.first.elapsed_us_p99 | 585.902 | 84.196 | -85.63% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.first.first_row_us_p50 | 50.099 | 5.148 | -89.72% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.first.first_row_us_p95 | 50.099 | 5.148 | -89.72% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.first.first_row_us_p99 | 50.099 | 5.148 | -89.72% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.first.points_per_second | 3413540.1483524544 | 23754097.581832867 | +595.88% | higher is better |
| aggregate | aggregate.sum.series_8.window_5.warm.elapsed_us_p50 | 584.523 | 79.8 | -86.35% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.warm.elapsed_us_p95 | 600.808 | 80.862 | -86.54% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.warm.elapsed_us_p99 | 600.808 | 80.862 | -86.54% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.warm.first_row_us_p50 | 49.877 | 4.719 | -90.54% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.warm.first_row_us_p95 | 49.992 | 4.851 | -90.30% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.warm.first_row_us_p99 | 49.992 | 4.851 | -90.30% | lower is better |
| aggregate | aggregate.sum.series_8.window_5.warm.points_per_second | 3374431.0920080817 | 24927709.64203809 | +638.72% | higher is better |
| aggregate | iterations | 3.0 | 3.0 | +0.00% | compare directly |
| aggregate | operations | 5.0 | 5.0 | +0.00% | compare directly |
| aggregate | series_dimensions | 3.0 | 3.0 | +0.00% | compare directly |
| aggregate | window_dimensions | 5.0 | 5.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.checkpoint_seconds_p50 | 0.0445511 | 0.0413575 | -7.17% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.checkpoint_seconds_p95 | 0.259133 | 0.0429763 | -83.42% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.checkpoint_seconds_p99 | 0.259133 | 0.0429763 | -83.42% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.compaction_read_bytes_delta_p50 | 0.0 | 8424000.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.compaction_read_bytes_delta_p95 | 0.0 | 9624000.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.compaction_read_bytes_delta_p99 | 0.0 | 9624000.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.compaction_seconds_p50 | 0.0 | 0.0990274 | n/a | lower is better |
| checkpoint_flush_and_compaction | checkpoint.compaction_seconds_p95 | 0.0 | 0.111017 | n/a | lower is better |
| checkpoint_flush_and_compaction | checkpoint.compaction_seconds_p99 | 0.0 | 0.111017 | n/a | lower is better |
| checkpoint_flush_and_compaction | checkpoint.compaction_write_bytes_delta_p50 | 0.0 | 8552120.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.compaction_write_bytes_delta_p95 | 0.0 | 9752120.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.compaction_write_bytes_delta_p99 | 0.0 | 9752120.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.directory_bytes_after_p50 | 9836137.0 | 8576309.0 | -12.81% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.directory_bytes_after_p95 | 11272197.0 | 9776309.0 | -13.27% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.directory_bytes_after_p99 | 11272197.0 | 9776309.0 | -13.27% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.directory_bytes_before_p50 | 8472197.0 | 7376309.0 | -12.94% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.directory_bytes_before_p95 | 9836137.0 | 8576309.0 | -12.81% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.directory_bytes_before_p99 | 9836137.0 | 8576309.0 | -12.81% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.durable_cycle_seconds_p50 | 0.0445511 | 0.140162 | +214.61% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.durable_cycle_seconds_p95 | 0.259133 | 0.150779 | -41.81% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.durable_cycle_seconds_p99 | 0.259133 | 0.150779 | -41.81% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.foreground_write_seconds_p50 | 0.0856728 | 0.0618528 | -27.80% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.foreground_write_seconds_p95 | 0.10822 | 0.0899741 | -16.86% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.foreground_write_seconds_p99 | 0.10822 | 0.0899741 | -16.86% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_1.checkpoint_seconds | 0.0445511 | 0.0429763 | -3.53% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_1.compaction_read_bytes_delta | 0.0 | 7216000.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.compaction_seconds | 0.0 | 0.0875884 | n/a | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_1.compaction_write_bytes_delta | 0.0 | 7352120.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.directory_bytes_after | 8472197.0 | 7376309.0 | -12.94% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.directory_bytes_before | 7036137.0 | 6128309.0 | -12.90% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.durable_cycle_seconds | 0.0445511 | 0.13057 | +193.08% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_1.foreground_write_seconds | 0.0856728 | 0.0899741 | +5.02% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_1.segment_bytes_written_delta | 1436048.0 | 8656240.0 | +502.78% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.segment_files_after | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.segment_files_before | 1.0 | 1.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_1.wal_bytes_after | 36.0 | 36.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.checkpoint_seconds | 0.259133 | 0.0413575 | -84.04% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_2.compaction_read_bytes_delta | 0.0 | 8424000.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.compaction_seconds | 0.0 | 0.0990274 | n/a | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_2.compaction_write_bytes_delta | 0.0 | 8552120.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.directory_bytes_after | 9836137.0 | 8576309.0 | -12.81% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.directory_bytes_before | 8472197.0 | 7376309.0 | -12.94% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.durable_cycle_seconds | 0.259133 | 0.140162 | -45.91% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_2.foreground_write_seconds | 0.10822 | 0.0618528 | -42.85% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_2.segment_bytes_written_delta | 9836048.0 | 9856240.0 | +0.21% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.segment_files_after | 1.0 | 1.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.segment_files_before | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_2.wal_bytes_after | 36.0 | 36.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.checkpoint_seconds | 0.0366247 | 0.038569 | +5.31% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_3.compaction_read_bytes_delta | 0.0 | 9624000.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.compaction_seconds | 0.0 | 0.111017 | n/a | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_3.compaction_write_bytes_delta | 0.0 | 9752120.0 | n/a | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.directory_bytes_after | 11272197.0 | 9776309.0 | -13.27% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.directory_bytes_before | 9836137.0 | 8576309.0 | -12.81% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.durable_cycle_seconds | 0.0366247 | 0.150779 | +311.69% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_3.foreground_write_seconds | 0.0659284 | 0.057607 | -12.62% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.round_3.segment_bytes_written_delta | 1436048.0 | 11056240.0 | +669.91% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.segment_files_after | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.segment_files_before | 1.0 | 1.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.round_3.wal_bytes_after | 36.0 | 36.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_bytes_written_delta_p50 | 1436048.0 | 9856240.0 | +586.34% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_bytes_written_delta_p95 | 9836048.0 | 11056240.0 | +12.41% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_bytes_written_delta_p99 | 9836048.0 | 11056240.0 | +12.41% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_files_after_p50 | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_files_after_p95 | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_files_after_p99 | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_files_before_p50 | 1.0 | 1.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_files_before_p95 | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_files_before_p99 | 2.0 | 1.0 | -50.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.segment_write_amplification | 3.53004 | 8.213533333333332 | +132.68% | lower is better |
| checkpoint_flush_and_compaction | checkpoint.wal_bytes_after_p50 | 36.0 | 36.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.wal_bytes_after_p95 | 36.0 | 36.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint.wal_bytes_after_p99 | 36.0 | 36.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | checkpoint_segment_read_bytes | 35340032.0 | 25264000.0 | -28.51% | compare directly |
| checkpoint_flush_and_compaction | completed_checkpoints | 5.0 | 4.0 | -20.00% | compare directly |
| checkpoint_flush_and_compaction | disk_bytes | 11272197.0 | 9776309.0 | -13.27% | lower is better |
| checkpoint_flush_and_compaction | rounds | 3.0 | 3.0 | +0.00% | compare directly |
| checkpoint_flush_and_compaction | segment_bytes_written | 23450256.0 | 35672840.0 | +52.12% | compare directly |
| checkpoint_flush_and_compaction | segment_files | 2.0 | 1.0 | -50.00% | compare directly |
| expiration_0pct | cutoff | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | disk_after_checkpoint_bytes | 7072197.0 | 6545045.0 | -7.45% | lower is better |
| expiration_0pct | disk_after_logical_bytes | 7072233.0 | 6545081.0 | -7.45% | lower is better |
| expiration_0pct | disk_before_bytes | 7072197.0 | 6545045.0 | -7.45% | lower is better |
| expiration_0pct | expiration.boundary_compaction.directory_bytes_p50 | None | 6545045.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.directory_bytes_p95 | None | 6545045.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.directory_bytes_p99 | None | 6545045.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.elapsed_us_p50 | None | 2.724 | n/a | lower is better |
| expiration_0pct | expiration.boundary_compaction.elapsed_us_p95 | None | 2.724 | n/a | lower is better |
| expiration_0pct | expiration.boundary_compaction.elapsed_us_p99 | None | 2.724 | n/a | lower is better |
| expiration_0pct | expiration.boundary_compaction.expired_points_filtered_p50 | None | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.expired_points_filtered_p95 | None | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.expired_points_filtered_p99 | None | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.segment_bytes_written_delta_p50 | None | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.segment_bytes_written_delta_p95 | None | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.segment_bytes_written_delta_p99 | None | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.segment_files_p50 | None | 5.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.segment_files_p95 | None | 5.0 | n/a | compare directly |
| expiration_0pct | expiration.boundary_compaction.segment_files_p99 | None | 5.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.directory_bytes_p50 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_0pct | expiration.logical_expire.directory_bytes_p95 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_0pct | expiration.logical_expire.directory_bytes_p99 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_0pct | expiration.logical_expire.elapsed_us_p50 | 3099.57 | 3163.63 | +2.07% | lower is better |
| expiration_0pct | expiration.logical_expire.elapsed_us_p95 | 3099.57 | 3163.63 | +2.07% | lower is better |
| expiration_0pct | expiration.logical_expire.elapsed_us_p99 | 3099.57 | 3163.63 | +2.07% | lower is better |
| expiration_0pct | expiration.logical_expire.expired_points_filtered_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.expired_points_filtered_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.expired_points_filtered_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.segment_bytes_written_delta_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.segment_bytes_written_delta_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.segment_bytes_written_delta_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.logical_expire.segment_files_p50 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | expiration.logical_expire.segment_files_p95 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | expiration.logical_expire.segment_files_p99 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | expiration.physical_flush.directory_bytes_p50 | 7072197.0 | 6545045.0 | -7.45% | compare directly |
| expiration_0pct | expiration.physical_flush.directory_bytes_p95 | 7072197.0 | 6545045.0 | -7.45% | compare directly |
| expiration_0pct | expiration.physical_flush.directory_bytes_p99 | 7072197.0 | 6545045.0 | -7.45% | compare directly |
| expiration_0pct | expiration.physical_flush.elapsed_us_p50 | 59021.6 | 10802.0 | -81.70% | lower is better |
| expiration_0pct | expiration.physical_flush.elapsed_us_p95 | 59021.6 | 10802.0 | -81.70% | lower is better |
| expiration_0pct | expiration.physical_flush.elapsed_us_p99 | 59021.6 | 10802.0 | -81.70% | lower is better |
| expiration_0pct | expiration.physical_flush.expired_points_filtered_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.physical_flush.expired_points_filtered_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.physical_flush.expired_points_filtered_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | expiration.physical_flush.segment_bytes_written_delta_p50 | 1436048.0 | 0.0 | -100.00% | compare directly |
| expiration_0pct | expiration.physical_flush.segment_bytes_written_delta_p95 | 1436048.0 | 0.0 | -100.00% | compare directly |
| expiration_0pct | expiration.physical_flush.segment_bytes_written_delta_p99 | 1436048.0 | 0.0 | -100.00% | compare directly |
| expiration_0pct | expiration.physical_flush.segment_files_p50 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | expiration.physical_flush.segment_files_p95 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | expiration.physical_flush.segment_files_p99 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | expired_points_filtered | 0.0 | 0.0 | n/a | compare directly |
| expiration_0pct | segment_files_after | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | segment_files_before | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_0pct | timestamps | 250.0 | 250.0 | +0.00% | compare directly |
| expiration_50pct | cutoff | 125.0 | 125.0 | +0.00% | compare directly |
| expiration_50pct | disk_after_checkpoint_bytes | 3536137.0 | 3128309.0 | -11.53% | lower is better |
| expiration_50pct | disk_after_logical_bytes | 7072233.0 | 6545081.0 | -7.45% | lower is better |
| expiration_50pct | disk_before_bytes | 7072197.0 | 6545045.0 | -7.45% | lower is better |
| expiration_50pct | expiration.boundary_compaction.directory_bytes_p50 | None | 3128309.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.directory_bytes_p95 | None | 3128309.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.directory_bytes_p99 | None | 3128309.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.elapsed_us_p50 | None | 52137.3 | n/a | lower is better |
| expiration_50pct | expiration.boundary_compaction.elapsed_us_p95 | None | 52137.3 | n/a | lower is better |
| expiration_50pct | expiration.boundary_compaction.elapsed_us_p99 | None | 52137.3 | n/a | lower is better |
| expiration_50pct | expiration.boundary_compaction.expired_points_filtered_p50 | None | 125000.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.expired_points_filtered_p95 | None | 125000.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.expired_points_filtered_p99 | None | 125000.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.segment_bytes_written_delta_p50 | None | 3104120.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.segment_bytes_written_delta_p95 | None | 3104120.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.segment_bytes_written_delta_p99 | None | 3104120.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.segment_files_p50 | None | 1.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.segment_files_p95 | None | 1.0 | n/a | compare directly |
| expiration_50pct | expiration.boundary_compaction.segment_files_p99 | None | 1.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.directory_bytes_p50 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_50pct | expiration.logical_expire.directory_bytes_p95 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_50pct | expiration.logical_expire.directory_bytes_p99 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_50pct | expiration.logical_expire.elapsed_us_p50 | 3047.03 | 3203.64 | +5.14% | lower is better |
| expiration_50pct | expiration.logical_expire.elapsed_us_p95 | 3047.03 | 3203.64 | +5.14% | lower is better |
| expiration_50pct | expiration.logical_expire.elapsed_us_p99 | 3047.03 | 3203.64 | +5.14% | lower is better |
| expiration_50pct | expiration.logical_expire.expired_points_filtered_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.expired_points_filtered_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.expired_points_filtered_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.segment_bytes_written_delta_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.segment_bytes_written_delta_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.segment_bytes_written_delta_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_50pct | expiration.logical_expire.segment_files_p50 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_50pct | expiration.logical_expire.segment_files_p95 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_50pct | expiration.logical_expire.segment_files_p99 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_50pct | expiration.physical_flush.directory_bytes_p50 | 3536137.0 | 3936677.0 | +11.33% | compare directly |
| expiration_50pct | expiration.physical_flush.directory_bytes_p95 | 3536137.0 | 3936677.0 | +11.33% | compare directly |
| expiration_50pct | expiration.physical_flush.directory_bytes_p99 | 3536137.0 | 3936677.0 | +11.33% | compare directly |
| expiration_50pct | expiration.physical_flush.elapsed_us_p50 | 140140.0 | 13363.1 | -90.46% | lower is better |
| expiration_50pct | expiration.physical_flush.elapsed_us_p95 | 140140.0 | 13363.1 | -90.46% | lower is better |
| expiration_50pct | expiration.physical_flush.elapsed_us_p99 | 140140.0 | 13363.1 | -90.46% | lower is better |
| expiration_50pct | expiration.physical_flush.expired_points_filtered_p50 | 125000.0 | 100000.0 | -20.00% | compare directly |
| expiration_50pct | expiration.physical_flush.expired_points_filtered_p95 | 125000.0 | 100000.0 | -20.00% | compare directly |
| expiration_50pct | expiration.physical_flush.expired_points_filtered_p99 | 125000.0 | 100000.0 | -20.00% | compare directly |
| expiration_50pct | expiration.physical_flush.segment_bytes_written_delta_p50 | 3536048.0 | 0.0 | -100.00% | compare directly |
| expiration_50pct | expiration.physical_flush.segment_bytes_written_delta_p95 | 3536048.0 | 0.0 | -100.00% | compare directly |
| expiration_50pct | expiration.physical_flush.segment_bytes_written_delta_p99 | 3536048.0 | 0.0 | -100.00% | compare directly |
| expiration_50pct | expiration.physical_flush.segment_files_p50 | 1.0 | 3.0 | +200.00% | compare directly |
| expiration_50pct | expiration.physical_flush.segment_files_p95 | 1.0 | 3.0 | +200.00% | compare directly |
| expiration_50pct | expiration.physical_flush.segment_files_p99 | 1.0 | 3.0 | +200.00% | compare directly |
| expiration_50pct | expired_points_filtered | 125000.0 | 125000.0 | +0.00% | compare directly |
| expiration_50pct | segment_files_after | 1.0 | 1.0 | +0.00% | compare directly |
| expiration_50pct | segment_files_before | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_50pct | timestamps | 250.0 | 250.0 | +0.00% | compare directly |
| expiration_90pct | cutoff | 225.0 | 225.0 | +0.00% | compare directly |
| expiration_90pct | disk_after_checkpoint_bytes | 736137.0 | 728309.0 | -1.06% | lower is better |
| expiration_90pct | disk_after_logical_bytes | 7072233.0 | 6545081.0 | -7.45% | lower is better |
| expiration_90pct | disk_before_bytes | 7072197.0 | 6545045.0 | -7.45% | lower is better |
| expiration_90pct | expiration.boundary_compaction.directory_bytes_p50 | None | 728309.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.directory_bytes_p95 | None | 728309.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.directory_bytes_p99 | None | 728309.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.elapsed_us_p50 | None | 28304.1 | n/a | lower is better |
| expiration_90pct | expiration.boundary_compaction.elapsed_us_p95 | None | 28304.1 | n/a | lower is better |
| expiration_90pct | expiration.boundary_compaction.elapsed_us_p99 | None | 28304.1 | n/a | lower is better |
| expiration_90pct | expiration.boundary_compaction.expired_points_filtered_p50 | None | 225000.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.expired_points_filtered_p95 | None | 225000.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.expired_points_filtered_p99 | None | 225000.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.segment_bytes_written_delta_p50 | None | 704120.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.segment_bytes_written_delta_p95 | None | 704120.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.segment_bytes_written_delta_p99 | None | 704120.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.segment_files_p50 | None | 1.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.segment_files_p95 | None | 1.0 | n/a | compare directly |
| expiration_90pct | expiration.boundary_compaction.segment_files_p99 | None | 1.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.directory_bytes_p50 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_90pct | expiration.logical_expire.directory_bytes_p95 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_90pct | expiration.logical_expire.directory_bytes_p99 | 7072233.0 | 6545081.0 | -7.45% | compare directly |
| expiration_90pct | expiration.logical_expire.elapsed_us_p50 | 3138.0 | 3237.89 | +3.18% | lower is better |
| expiration_90pct | expiration.logical_expire.elapsed_us_p95 | 3138.0 | 3237.89 | +3.18% | lower is better |
| expiration_90pct | expiration.logical_expire.elapsed_us_p99 | 3138.0 | 3237.89 | +3.18% | lower is better |
| expiration_90pct | expiration.logical_expire.expired_points_filtered_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.expired_points_filtered_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.expired_points_filtered_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.segment_bytes_written_delta_p50 | 0.0 | 0.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.segment_bytes_written_delta_p95 | 0.0 | 0.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.segment_bytes_written_delta_p99 | 0.0 | 0.0 | n/a | compare directly |
| expiration_90pct | expiration.logical_expire.segment_files_p50 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_90pct | expiration.logical_expire.segment_files_p95 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_90pct | expiration.logical_expire.segment_files_p99 | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_90pct | expiration.physical_flush.directory_bytes_p50 | 736137.0 | 1328309.0 | +80.44% | compare directly |
| expiration_90pct | expiration.physical_flush.directory_bytes_p95 | 736137.0 | 1328309.0 | +80.44% | compare directly |
| expiration_90pct | expiration.physical_flush.directory_bytes_p99 | 736137.0 | 1328309.0 | +80.44% | compare directly |
| expiration_90pct | expiration.physical_flush.elapsed_us_p50 | 93704.5 | 13641.3 | -85.44% | lower is better |
| expiration_90pct | expiration.physical_flush.elapsed_us_p95 | 93704.5 | 13641.3 | -85.44% | lower is better |
| expiration_90pct | expiration.physical_flush.elapsed_us_p99 | 93704.5 | 13641.3 | -85.44% | lower is better |
| expiration_90pct | expiration.physical_flush.expired_points_filtered_p50 | 225000.0 | 200000.0 | -11.11% | compare directly |
| expiration_90pct | expiration.physical_flush.expired_points_filtered_p95 | 225000.0 | 200000.0 | -11.11% | compare directly |
| expiration_90pct | expiration.physical_flush.expired_points_filtered_p99 | 225000.0 | 200000.0 | -11.11% | compare directly |
| expiration_90pct | expiration.physical_flush.segment_bytes_written_delta_p50 | 736048.0 | 0.0 | -100.00% | compare directly |
| expiration_90pct | expiration.physical_flush.segment_bytes_written_delta_p95 | 736048.0 | 0.0 | -100.00% | compare directly |
| expiration_90pct | expiration.physical_flush.segment_bytes_written_delta_p99 | 736048.0 | 0.0 | -100.00% | compare directly |
| expiration_90pct | expiration.physical_flush.segment_files_p50 | 1.0 | 1.0 | +0.00% | compare directly |
| expiration_90pct | expiration.physical_flush.segment_files_p95 | 1.0 | 1.0 | +0.00% | compare directly |
| expiration_90pct | expiration.physical_flush.segment_files_p99 | 1.0 | 1.0 | +0.00% | compare directly |
| expiration_90pct | expired_points_filtered | 225000.0 | 225000.0 | +0.00% | compare directly |
| expiration_90pct | segment_files_after | 1.0 | 1.0 | +0.00% | compare directly |
| expiration_90pct | segment_files_before | 2.0 | 5.0 | +150.00% | compare directly |
| expiration_90pct | timestamps | 250.0 | 250.0 | +0.00% | compare directly |
| fixture | checkpoint_seconds | 0.170369 | 0.0690858 | -59.45% | lower is better |
| fixture | disk_bytes | 7036137.0 | 6232493.0 | -11.42% | lower is better |
| fixture | memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| fixture | points_per_second | 461008.0 | 501467.0 | +8.78% | higher is better |
| fixture | segment_bytes_written | 10742112.0 | 6208240.0 | -42.21% | compare directly |
| fixture | timestamps | 250.0 | 250.0 | +0.00% | compare directly |
| fixture | write_seconds | 0.54229 | 0.498537 | -8.07% | lower is better |
| mixed_4w16r | avg_wal_sync_us | 2860.13 | 2871.53 | +0.40% | compare directly |
| mixed_4w16r | checkpoints | 10.0 | 10.0 | +0.00% | compare directly |
| mixed_4w16r | compaction_read_bytes | None | 4887688.0 | n/a | compare directly |
| mixed_4w16r | compaction_us | None | 343013.0 | n/a | compare directly |
| mixed_4w16r | compaction_write_bytes | None | 5903800.0 | n/a | compare directly |
| mixed_4w16r | compactions | None | 1.0 | n/a | compare directly |
| mixed_4w16r | drain_seconds | 0.199782 | 0.186422 | -6.69% | lower is better |
| mixed_4w16r | engine_active_queries_last | 6.0 | 15.0 | +150.00% | compare directly |
| mixed_4w16r | engine_active_queries_max | 15.0 | 16.0 | +6.67% | compare directly |
| mixed_4w16r | engine_background_error_active_last | None | 0.0 | n/a | lower is better |
| mixed_4w16r | engine_background_error_active_max | None | 0.0 | n/a | lower is better |
| mixed_4w16r | engine_buffered_points_last | 2000.0 | 10464.0 | +423.20% | compare directly |
| mixed_4w16r | engine_buffered_points_max | 17888.0 | 16384.0 | -8.41% | compare directly |
| mixed_4w16r | engine_compaction_bytes_read_last | None | 4887688.0 | n/a | compare directly |
| mixed_4w16r | engine_compaction_bytes_read_max | None | 4887688.0 | n/a | compare directly |
| mixed_4w16r | engine_compaction_bytes_written_last | None | 5903800.0 | n/a | compare directly |
| mixed_4w16r | engine_compaction_bytes_written_max | None | 5903800.0 | n/a | compare directly |
| mixed_4w16r | engine_compaction_microseconds_last | None | 343013.0 | n/a | lower is better |
| mixed_4w16r | engine_compaction_microseconds_max | None | 343013.0 | n/a | lower is better |
| mixed_4w16r | engine_completed_checkpoints_last | 9.0 | 9.0 | +0.00% | compare directly |
| mixed_4w16r | engine_completed_checkpoints_max | 9.0 | 9.0 | +0.00% | compare directly |
| mixed_4w16r | engine_completed_compactions_last | None | 1.0 | n/a | compare directly |
| mixed_4w16r | engine_completed_compactions_max | None | 1.0 | n/a | compare directly |
| mixed_4w16r | engine_completed_flushes_last | None | 9.0 | n/a | compare directly |
| mixed_4w16r | engine_completed_flushes_max | None | 9.0 | n/a | compare directly |
| mixed_4w16r | engine_flush_bytes_written_last | None | 4477176.0 | n/a | compare directly |
| mixed_4w16r | engine_flush_bytes_written_max | None | 4477176.0 | n/a | compare directly |
| mixed_4w16r | engine_flush_microseconds_last | None | 322690.0 | n/a | lower is better |
| mixed_4w16r | engine_flush_microseconds_max | None | 322690.0 | n/a | lower is better |
| mixed_4w16r | engine_frozen_generations_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r | engine_frozen_generations_max | None | 1.0 | n/a | compare directly |
| mixed_4w16r | engine_memory_used_bytes_last | 11283608.0 | 17863632.0 | +58.31% | lower is better |
| mixed_4w16r | engine_memory_used_bytes_max | 17497864.0 | 19079296.0 | +9.04% | lower is better |
| mixed_4w16r | engine_peak_rss_kib | 20760.0 | 25896.0 | +24.74% | lower is better |
| mixed_4w16r | engine_segment_bytes_pending_compaction_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r | engine_segment_bytes_pending_compaction_max | None | 6424744.0 | n/a | compare directly |
| mixed_4w16r | engine_segment_files_last | None | 4.0 | n/a | compare directly |
| mixed_4w16r | engine_segment_files_max | None | 8.0 | n/a | compare directly |
| mixed_4w16r | engine_time_windows_last | None | 1.0 | n/a | compare directly |
| mixed_4w16r | engine_time_windows_max | None | 1.0 | n/a | compare directly |
| mixed_4w16r | engine_wal_syncs_last | 4156.0 | 4873.0 | +17.25% | compare directly |
| mixed_4w16r | engine_wal_syncs_max | 4156.0 | 4873.0 | +17.25% | compare directly |
| mixed_4w16r | engine_write_backpressure_events_last | None | 0.0 | n/a | compare directly |
| mixed_4w16r | engine_write_backpressure_events_max | None | 0.0 | n/a | compare directly |
| mixed_4w16r | expired_points_filtered | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r | flush_bytes_written | None | 4739424.0 | n/a | compare directly |
| mixed_4w16r | flush_us | None | 354611.0 | n/a | compare directly |
| mixed_4w16r | flushes | None | 10.0 | n/a | compare directly |
| mixed_4w16r | last_cutoff | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r | latency_ms_p50 | 1.946258 | 1.081324 | -44.44% | lower is better |
| mixed_4w16r | latency_ms_p95 | 38.302338999999996 | 19.381467 | -49.40% | lower is better |
| mixed_4w16r | latency_ms_p99 | 51.753834999999995 | 37.439392000000005 | -27.66% | lower is better |
| mixed_4w16r | max_queue_wait_us | 73708.0 | 52274.0 | -29.08% | lower is better |
| mixed_4w16r | memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r | memory_used_bytes | 1097456.0 | 15433520.0 | +1306.30% | lower is better |
| mixed_4w16r | mixed_seconds | 60.039 | 60.0383 | -0.00% | lower is better |
| mixed_4w16r | ordering_retries | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r | queries_during_checkpoint | 6488.0 | 3226.0 | -50.28% | compare directly |
| mixed_4w16r | queries_during_compaction | None | 3828.0 | n/a | compare directly |
| mixed_4w16r | query_latency_ms_p50 | 1.7206700000000001 | 0.955708 | -44.46% | lower is better |
| mixed_4w16r | query_latency_ms_p95 | 35.282191 | 11.471115000000001 | -67.49% | lower is better |
| mixed_4w16r | query_latency_ms_p99 | 49.628192 | 14.973778 | -69.83% | lower is better |
| mixed_4w16r | query_operations_per_second | 3865.9833307794293 | 12065.51140603347 | +212.09% | higher is better |
| mixed_4w16r | queue_wait_us | 87726383.0 | 98730477.0 | +12.54% | lower is better |
| mixed_4w16r | queued_requests | 8329.0 | 9757.0 | +17.14% | compare directly |
| mixed_4w16r | readers | 16.0 | 16.0 | +0.00% | compare directly |
| mixed_4w16r | recovery_memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r | recovery_memory_used_bytes | 1097456.0 | 2809520.0 | +156.00% | lower is better |
| mixed_4w16r | recovery_peak_rss_kib | 4148.0 | 5060.0 | +21.99% | lower is better |
| mixed_4w16r | recovery_ready_seconds | 0.0105636 | 0.0168544 | +59.55% | lower is better |
| mixed_4w16r | recovery_verification_seconds | 0.176883 | 0.13093 | -25.98% | lower is better |
| mixed_4w16r | recovery_wal_bytes | 36.0 | 36.0 | +0.00% | compare directly |
| mixed_4w16r | recovery_wall_seconds | 0.187437 | 0.147945 | -21.07% | lower is better |
| mixed_4w16r | requested_seconds | 60.0 | 60.0 | +0.00% | lower is better |
| mixed_4w16r | retention_delays | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r | segment_bytes_written | 17214584.0 | 10644760.0 | -38.16% | compare directly |
| mixed_4w16r | wal_sync_us | 11889269.0 | 13996183.0 | +17.72% | compare directly |
| mixed_4w16r | write_batches_per_second | 138.72695656808597 | 162.5131999293783 | +17.15% | higher is better |
| mixed_4w16r | write_latency_ms_p50 | 26.269528 | 21.752411 | -17.20% | lower is better |
| mixed_4w16r | write_latency_ms_p95 | 50.146350999999996 | 39.738164 | -20.76% | lower is better |
| mixed_4w16r | write_latency_ms_p99 | 65.219154 | 44.96262 | -31.06% | lower is better |
| mixed_4w16r | write_points_per_second | 2219.6313050893755 | 2600.2111988700526 | +17.15% | higher is better |
| mixed_4w16r | writer_retries | 0.0 | 0.0 | n/a | compare directly |
| mixed_4w16r | writers | 4.0 | 4.0 | +0.00% | compare directly |
| mixed_4w16r | writes_during_checkpoint | 199.0 | 34.0 | -82.91% | compare directly |
| mixed_4w16r | writes_during_compaction | None | 52.0 | n/a | compare directly |
| mixed_4w16r_fixture | checkpoint_seconds | 0.0844741 | 0.131482 | +55.65% | lower is better |
| mixed_4w16r_fixture | disk_bytes | 3160137.0 | 3680597.0 | +16.47% | lower is better |
| mixed_4w16r_fixture | memory_limit_bytes | 402653184.0 | 402653184.0 | +0.00% | compare directly |
| mixed_4w16r_fixture | points_per_second | 641330.0 | 716890.0 | +11.78% | higher is better |
| mixed_4w16r_fixture | segment_bytes_written | 3160048.0 | 3440344.0 | +8.87% | compare directly |
| mixed_4w16r_fixture | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| mixed_4w16r_fixture | write_seconds | 0.155926 | 0.139491 | -10.54% | lower is better |
| recovery_acknowledged_sigkill | base_timestamps | 250.0 | 250.0 | +0.00% | compare directly |
| recovery_acknowledged_sigkill | kill_to_ready_seconds | 0.00489564 | 0.00441869 | -9.74% | lower is better |
| recovery_acknowledged_sigkill | memory_used_bytes | 870256.0 | 13718256.0 | +1476.35% | lower is better |
| recovery_acknowledged_sigkill | open_seconds | 0.00467531 | 0.00409954 | -12.32% | lower is better |
| recovery_acknowledged_sigkill | wal_bytes_before_kill | 240316.0 | 240316.0 | +0.00% | compare directly |
| recovery_acknowledged_sigkill | wal_replay_us | 3887.0 | 2091.0 | -46.21% | compare directly |
| scan | scan.empty_1.boundary.elapsed_us_p50 | 0.481 | 0.346 | -28.07% | lower is better |
| scan | scan.empty_1.boundary.elapsed_us_p95 | 0.481 | 0.346 | -28.07% | lower is better |
| scan | scan.empty_1.boundary.elapsed_us_p99 | 0.481 | 0.346 | -28.07% | lower is better |
| scan | scan.empty_1.boundary.first_row_us_p50 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_1.boundary.first_row_us_p95 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_1.boundary.first_row_us_p99 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_1000.boundary.elapsed_us_p50 | 0.244 | 0.172 | -29.51% | lower is better |
| scan | scan.empty_1000.boundary.elapsed_us_p95 | 0.244 | 0.172 | -29.51% | lower is better |
| scan | scan.empty_1000.boundary.elapsed_us_p99 | 0.244 | 0.172 | -29.51% | lower is better |
| scan | scan.empty_1000.boundary.first_row_us_p50 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_1000.boundary.first_row_us_p95 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_1000.boundary.first_row_us_p99 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_8.boundary.elapsed_us_p50 | 0.25 | 0.21 | -16.00% | lower is better |
| scan | scan.empty_8.boundary.elapsed_us_p95 | 0.25 | 0.21 | -16.00% | lower is better |
| scan | scan.empty_8.boundary.elapsed_us_p99 | 0.25 | 0.21 | -16.00% | lower is better |
| scan | scan.empty_8.boundary.first_row_us_p50 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_8.boundary.first_row_us_p95 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.empty_8.boundary.first_row_us_p99 | 0.0 | 0.0 | n/a | lower is better |
| scan | scan.range_1000_10_end.first_access.elapsed_us_p50 | 34973.1 | 19649.7 | -43.81% | lower is better |
| scan | scan.range_1000_10_end.first_access.elapsed_us_p95 | 34973.1 | 19649.7 | -43.81% | lower is better |
| scan | scan.range_1000_10_end.first_access.elapsed_us_p99 | 34973.1 | 19649.7 | -43.81% | lower is better |
| scan | scan.range_1000_10_end.first_access.first_row_us_p50 | 32007.4 | 18188.5 | -43.17% | lower is better |
| scan | scan.range_1000_10_end.first_access.first_row_us_p95 | 32007.4 | 18188.5 | -43.17% | lower is better |
| scan | scan.range_1000_10_end.first_access.first_row_us_p99 | 32007.4 | 18188.5 | -43.17% | lower is better |
| scan | scan.range_1000_10_end.first_access.points_per_second | 285934.0464528452 | 508913.6220909225 | +77.98% | higher is better |
| scan | scan.range_1000_10_end.warm.elapsed_us_p50 | 8840.05 | 1066.94 | -87.93% | lower is better |
| scan | scan.range_1000_10_end.warm.elapsed_us_p95 | 9006.4 | 1274.03 | -85.85% | lower is better |
| scan | scan.range_1000_10_end.warm.elapsed_us_p99 | 9006.4 | 1274.03 | -85.85% | lower is better |
| scan | scan.range_1000_10_end.warm.first_row_us_p50 | 5921.65 | 297.521 | -94.98% | lower is better |
| scan | scan.range_1000_10_end.warm.first_row_us_p95 | 6084.63 | 490.909 | -91.93% | lower is better |
| scan | scan.range_1000_10_end.warm.first_row_us_p99 | 6084.63 | 490.909 | -91.93% | lower is better |
| scan | scan.range_1000_10_end.warm.points_per_second | 1124760.0746165833 | 8891319.182798853 | +690.51% | higher is better |
| scan | scan.range_1000_10_start.first_access.elapsed_us_p50 | 44328.6 | 18929.0 | -57.30% | lower is better |
| scan | scan.range_1000_10_start.first_access.elapsed_us_p95 | 44328.6 | 18929.0 | -57.30% | lower is better |
| scan | scan.range_1000_10_start.first_access.elapsed_us_p99 | 44328.6 | 18929.0 | -57.30% | lower is better |
| scan | scan.range_1000_10_start.first_access.first_row_us_p50 | 40375.6 | 17876.8 | -55.72% | lower is better |
| scan | scan.range_1000_10_start.first_access.first_row_us_p95 | 40375.6 | 17876.8 | -55.72% | lower is better |
| scan | scan.range_1000_10_start.first_access.first_row_us_p99 | 40375.6 | 17876.8 | -55.72% | lower is better |
| scan | scan.range_1000_10_start.first_access.points_per_second | 225587.99510925228 | 528289.9255111205 | +134.18% | higher is better |
| scan | scan.range_1000_10_start.warm.elapsed_us_p50 | 9819.11 | 1085.74 | -88.94% | lower is better |
| scan | scan.range_1000_10_start.warm.elapsed_us_p95 | 9896.2 | 1293.38 | -86.93% | lower is better |
| scan | scan.range_1000_10_start.warm.elapsed_us_p99 | 9896.2 | 1293.38 | -86.93% | lower is better |
| scan | scan.range_1000_10_start.warm.first_row_us_p50 | 6129.0 | 289.317 | -95.28% | lower is better |
| scan | scan.range_1000_10_start.warm.first_row_us_p95 | 6208.38 | 498.529 | -91.97% | lower is better |
| scan | scan.range_1000_10_start.warm.first_row_us_p99 | 6208.38 | 498.529 | -91.97% | lower is better |
| scan | scan.range_1000_10_start.warm.points_per_second | 1014627.1181926448 | 8815524.13800703 | +768.84% | higher is better |
| scan | scan.range_1000_1_end.first_access.elapsed_us_p50 | 32336.8 | 18357.5 | -43.23% | lower is better |
| scan | scan.range_1000_1_end.first_access.elapsed_us_p95 | 32336.8 | 18357.5 | -43.23% | lower is better |
| scan | scan.range_1000_1_end.first_access.elapsed_us_p99 | 32336.8 | 18357.5 | -43.23% | lower is better |
| scan | scan.range_1000_1_end.first_access.first_row_us_p50 | 32109.2 | 18239.9 | -43.19% | lower is better |
| scan | scan.range_1000_1_end.first_access.first_row_us_p95 | 32109.2 | 18239.9 | -43.19% | lower is better |
| scan | scan.range_1000_1_end.first_access.first_row_us_p99 | 32109.2 | 18239.9 | -43.19% | lower is better |
| scan | scan.range_1000_1_end.first_access.points_per_second | 30924.519432968013 | 54473.64837259975 | +76.15% | higher is better |
| scan | scan.range_1000_1_end.warm.elapsed_us_p50 | 5915.19 | 363.033 | -93.86% | lower is better |
| scan | scan.range_1000_1_end.warm.elapsed_us_p95 | 6241.14 | 574.965 | -90.79% | lower is better |
| scan | scan.range_1000_1_end.warm.elapsed_us_p99 | 6241.14 | 574.965 | -90.79% | lower is better |
| scan | scan.range_1000_1_end.warm.first_row_us_p50 | 5759.82 | 288.694 | -94.99% | lower is better |
| scan | scan.range_1000_1_end.warm.first_row_us_p95 | 6070.23 | 499.509 | -91.77% | lower is better |
| scan | scan.range_1000_1_end.warm.first_row_us_p99 | 6070.23 | 499.509 | -91.77% | lower is better |
| scan | scan.range_1000_1_end.warm.points_per_second | 166780.70297232395 | 2336557.7830739752 | +1300.98% | higher is better |
| scan | scan.range_1000_1_start.first_access.elapsed_us_p50 | 40496.1 | 18868.8 | -53.41% | lower is better |
| scan | scan.range_1000_1_start.first_access.elapsed_us_p95 | 40496.1 | 18868.8 | -53.41% | lower is better |
| scan | scan.range_1000_1_start.first_access.elapsed_us_p99 | 40496.1 | 18868.8 | -53.41% | lower is better |
| scan | scan.range_1000_1_start.first_access.first_row_us_p50 | 39450.2 | 18672.9 | -52.67% | lower is better |
| scan | scan.range_1000_1_start.first_access.first_row_us_p95 | 39450.2 | 18672.9 | -52.67% | lower is better |
| scan | scan.range_1000_1_start.first_access.first_row_us_p99 | 39450.2 | 18672.9 | -52.67% | lower is better |
| scan | scan.range_1000_1_start.first_access.points_per_second | 24693.7359400041 | 52997.540914101584 | +114.62% | higher is better |
| scan | scan.range_1000_1_start.warm.elapsed_us_p50 | 6728.52 | 366.204 | -94.56% | lower is better |
| scan | scan.range_1000_1_start.warm.elapsed_us_p95 | 6911.2 | 610.638 | -91.16% | lower is better |
| scan | scan.range_1000_1_start.warm.elapsed_us_p99 | 6911.2 | 610.638 | -91.16% | lower is better |
| scan | scan.range_1000_1_start.warm.first_row_us_p50 | 5955.01 | 286.601 | -95.19% | lower is better |
| scan | scan.range_1000_1_start.warm.first_row_us_p95 | 6102.93 | 520.369 | -91.47% | lower is better |
| scan | scan.range_1000_1_start.warm.first_row_us_p99 | 6102.93 | 520.369 | -91.47% | lower is better |
| scan | scan.range_1000_1_start.warm.points_per_second | 147249.27314077545 | 2324566.4247761588 | +1478.66% | higher is better |
| scan | scan.range_1000_250_start.first_access.elapsed_us_p50 | 120244.0 | 55738.4 | -53.65% | lower is better |
| scan | scan.range_1000_250_start.first_access.elapsed_us_p95 | 120244.0 | 55738.4 | -53.65% | lower is better |
| scan | scan.range_1000_250_start.first_access.elapsed_us_p99 | 120244.0 | 55738.4 | -53.65% | lower is better |
| scan | scan.range_1000_250_start.first_access.first_row_us_p50 | 40636.5 | 26406.6 | -35.02% | lower is better |
| scan | scan.range_1000_250_start.first_access.first_row_us_p95 | 40636.5 | 26406.6 | -35.02% | lower is better |
| scan | scan.range_1000_250_start.first_access.first_row_us_p99 | 40636.5 | 26406.6 | -35.02% | lower is better |
| scan | scan.range_1000_250_start.first_access.points_per_second | 2079105.8181697216 | 4485238.184088528 | +115.73% | higher is better |
| scan | scan.range_1000_250_start.warm.elapsed_us_p50 | 85773.8 | 30239.6 | -64.74% | lower is better |
| scan | scan.range_1000_250_start.warm.elapsed_us_p95 | 85877.1 | 30506.6 | -64.48% | lower is better |
| scan | scan.range_1000_250_start.warm.elapsed_us_p99 | 85877.1 | 30506.6 | -64.48% | lower is better |
| scan | scan.range_1000_250_start.warm.first_row_us_p50 | 6401.48 | 1016.52 | -84.12% | lower is better |
| scan | scan.range_1000_250_start.warm.first_row_us_p95 | 6454.07 | 1080.15 | -83.26% | lower is better |
| scan | scan.range_1000_250_start.warm.first_row_us_p99 | 6454.07 | 1080.15 | -83.26% | lower is better |
| scan | scan.range_1000_250_start.warm.points_per_second | 2914642.932923573 | 8256963.30357799 | +183.29% | higher is better |
| scan | scan.range_1_10_end.first_access.elapsed_us_p50 | 618.992 | 685.759 | +10.79% | lower is better |
| scan | scan.range_1_10_end.first_access.elapsed_us_p95 | 618.992 | 685.759 | +10.79% | lower is better |
| scan | scan.range_1_10_end.first_access.elapsed_us_p99 | 618.992 | 685.759 | +10.79% | lower is better |
| scan | scan.range_1_10_end.first_access.first_row_us_p50 | 616.466 | 685.076 | +11.13% | lower is better |
| scan | scan.range_1_10_end.first_access.first_row_us_p95 | 616.466 | 685.076 | +11.13% | lower is better |
| scan | scan.range_1_10_end.first_access.first_row_us_p99 | 616.466 | 685.076 | +11.13% | lower is better |
| scan | scan.range_1_10_end.first_access.points_per_second | 16155.297645203817 | 14582.38244047836 | -9.74% | higher is better |
| scan | scan.range_1_10_end.warm.elapsed_us_p50 | 7.582 | 0.726 | -90.42% | lower is better |
| scan | scan.range_1_10_end.warm.elapsed_us_p95 | 7.93 | 0.941 | -88.13% | lower is better |
| scan | scan.range_1_10_end.warm.elapsed_us_p99 | 7.93 | 0.941 | -88.13% | lower is better |
| scan | scan.range_1_10_end.warm.first_row_us_p50 | 5.313 | 0.393 | -92.60% | lower is better |
| scan | scan.range_1_10_end.warm.first_row_us_p95 | 5.628 | 0.554 | -90.16% | lower is better |
| scan | scan.range_1_10_end.warm.first_row_us_p99 | 5.628 | 0.554 | -90.16% | lower is better |
| scan | scan.range_1_10_end.warm.points_per_second | 1306293.0668495477 | 12874155.133569358 | +885.55% | higher is better |
| scan | scan.range_1_10_start.first_access.elapsed_us_p50 | 1383.12 | 683.344 | -50.59% | lower is better |
| scan | scan.range_1_10_start.first_access.elapsed_us_p95 | 1383.12 | 683.344 | -50.59% | lower is better |
| scan | scan.range_1_10_start.first_access.elapsed_us_p99 | 1383.12 | 683.344 | -50.59% | lower is better |
| scan | scan.range_1_10_start.first_access.first_row_us_p50 | 1379.79 | 682.652 | -50.52% | lower is better |
| scan | scan.range_1_10_start.first_access.first_row_us_p95 | 1379.79 | 682.652 | -50.52% | lower is better |
| scan | scan.range_1_10_start.first_access.first_row_us_p99 | 1379.79 | 682.652 | -50.52% | lower is better |
| scan | scan.range_1_10_start.first_access.points_per_second | 7230.030655329979 | 14633.917909574093 | +102.40% | higher is better |
| scan | scan.range_1_10_start.warm.elapsed_us_p50 | 8.09 | 0.75 | -90.73% | lower is better |
| scan | scan.range_1_10_start.warm.elapsed_us_p95 | 8.535 | 0.937 | -89.02% | lower is better |
| scan | scan.range_1_10_start.warm.elapsed_us_p99 | 8.535 | 0.937 | -89.02% | lower is better |
| scan | scan.range_1_10_start.warm.first_row_us_p50 | 5.328 | 0.393 | -92.62% | lower is better |
| scan | scan.range_1_10_start.warm.first_row_us_p95 | 5.754 | 0.565 | -90.18% | lower is better |
| scan | scan.range_1_10_start.warm.first_row_us_p99 | 5.754 | 0.565 | -90.18% | lower is better |
| scan | scan.range_1_10_start.warm.points_per_second | 1218731.9094482192 | 12734797.835084368 | +944.92% | higher is better |
| scan | scan.range_1_1_end.first_access.elapsed_us_p50 | 695.25 | 674.214 | -3.03% | lower is better |
| scan | scan.range_1_1_end.first_access.elapsed_us_p95 | 695.25 | 674.214 | -3.03% | lower is better |
| scan | scan.range_1_1_end.first_access.elapsed_us_p99 | 695.25 | 674.214 | -3.03% | lower is better |
| scan | scan.range_1_1_end.first_access.first_row_us_p50 | 694.734 | 673.74 | -3.02% | lower is better |
| scan | scan.range_1_1_end.first_access.first_row_us_p95 | 694.734 | 673.74 | -3.02% | lower is better |
| scan | scan.range_1_1_end.first_access.first_row_us_p99 | 694.734 | 673.74 | -3.02% | lower is better |
| scan | scan.range_1_1_end.first_access.points_per_second | 1438.331535418914 | 1483.2085954904524 | +3.12% | higher is better |
| scan | scan.range_1_1_end.warm.elapsed_us_p50 | 5.32 | 0.549 | -89.68% | lower is better |
| scan | scan.range_1_1_end.warm.elapsed_us_p95 | 5.813 | 0.762 | -86.89% | lower is better |
| scan | scan.range_1_1_end.warm.elapsed_us_p99 | 5.813 | 0.762 | -86.89% | lower is better |
| scan | scan.range_1_1_end.warm.first_row_us_p50 | 5.081 | 0.368 | -92.76% | lower is better |
| scan | scan.range_1_1_end.warm.first_row_us_p95 | 5.557 | 0.574 | -89.67% | lower is better |
| scan | scan.range_1_1_end.warm.first_row_us_p99 | 5.557 | 0.574 | -89.67% | lower is better |
| scan | scan.range_1_1_end.warm.points_per_second | 183032.85439736434 | 1628664.4951140066 | +789.82% | higher is better |
| scan | scan.range_1_1_start.first_access.elapsed_us_p50 | 1563.12 | 713.913 | -54.33% | lower is better |
| scan | scan.range_1_1_start.first_access.elapsed_us_p95 | 1563.12 | 713.913 | -54.33% | lower is better |
| scan | scan.range_1_1_start.first_access.elapsed_us_p99 | 1563.12 | 713.913 | -54.33% | lower is better |
| scan | scan.range_1_1_start.first_access.first_row_us_p50 | 1558.43 | 712.355 | -54.29% | lower is better |
| scan | scan.range_1_1_start.first_access.first_row_us_p95 | 1558.43 | 712.355 | -54.29% | lower is better |
| scan | scan.range_1_1_start.first_access.first_row_us_p99 | 1558.43 | 712.355 | -54.29% | lower is better |
| scan | scan.range_1_1_start.first_access.points_per_second | 639.7461487281847 | 1400.7309013843424 | +118.95% | higher is better |
| scan | scan.range_1_1_start.warm.elapsed_us_p50 | 5.871 | 0.581 | -90.10% | lower is better |
| scan | scan.range_1_1_start.warm.elapsed_us_p95 | 6.983 | 1.191 | -82.94% | lower is better |
| scan | scan.range_1_1_start.warm.elapsed_us_p99 | 6.983 | 1.191 | -82.94% | lower is better |
| scan | scan.range_1_1_start.warm.first_row_us_p50 | 5.611 | 0.379 | -93.25% | lower is better |
| scan | scan.range_1_1_start.warm.first_row_us_p95 | 6.604 | 0.966 | -85.37% | lower is better |
| scan | scan.range_1_1_start.warm.first_row_us_p99 | 6.604 | 0.966 | -85.37% | lower is better |
| scan | scan.range_1_1_start.warm.points_per_second | 162311.31309852298 | 1323188.8852133644 | +715.22% | higher is better |
| scan | scan.range_1_250_start.first_access.elapsed_us_p50 | 1384.04 | 1381.0 | -0.22% | lower is better |
| scan | scan.range_1_250_start.first_access.elapsed_us_p95 | 1384.04 | 1381.0 | -0.22% | lower is better |
| scan | scan.range_1_250_start.first_access.elapsed_us_p99 | 1384.04 | 1381.0 | -0.22% | lower is better |
| scan | scan.range_1_250_start.first_access.first_row_us_p50 | 1313.49 | 1376.08 | +4.77% | lower is better |
| scan | scan.range_1_250_start.first_access.first_row_us_p95 | 1313.49 | 1376.08 | +4.77% | lower is better |
| scan | scan.range_1_250_start.first_access.first_row_us_p99 | 1313.49 | 1376.08 | +4.77% | lower is better |
| scan | scan.range_1_250_start.first_access.points_per_second | 180630.61761220774 | 181028.24040550325 | +0.22% | higher is better |
| scan | scan.range_1_250_start.warm.elapsed_us_p50 | 67.889 | 5.064 | -92.54% | lower is better |
| scan | scan.range_1_250_start.warm.elapsed_us_p95 | 68.762 | 5.593 | -91.87% | lower is better |
| scan | scan.range_1_250_start.warm.elapsed_us_p99 | 68.762 | 5.593 | -91.87% | lower is better |
| scan | scan.range_1_250_start.warm.first_row_us_p50 | 5.398 | 0.58 | -89.26% | lower is better |
| scan | scan.range_1_250_start.warm.first_row_us_p95 | 5.751 | 0.962 | -83.27% | lower is better |
| scan | scan.range_1_250_start.warm.first_row_us_p99 | 5.751 | 0.962 | -83.27% | lower is better |
| scan | scan.range_1_250_start.warm.points_per_second | 3644275.026147673 | 47984644.91362764 | +1216.71% | higher is better |
| scan | scan.range_8_10_end.first_access.elapsed_us_p50 | 1541.3 | 1565.0 | +1.54% | lower is better |
| scan | scan.range_8_10_end.first_access.elapsed_us_p95 | 1541.3 | 1565.0 | +1.54% | lower is better |
| scan | scan.range_8_10_end.first_access.elapsed_us_p99 | 1541.3 | 1565.0 | +1.54% | lower is better |
| scan | scan.range_8_10_end.first_access.first_row_us_p50 | 1521.92 | 1562.25 | +2.65% | lower is better |
| scan | scan.range_8_10_end.first_access.first_row_us_p95 | 1521.92 | 1562.25 | +2.65% | lower is better |
| scan | scan.range_8_10_end.first_access.first_row_us_p99 | 1521.92 | 1562.25 | +2.65% | lower is better |
| scan | scan.range_8_10_end.first_access.points_per_second | 51904.23668331928 | 51118.21086261981 | -1.51% | higher is better |
| scan | scan.range_8_10_end.warm.elapsed_us_p50 | 57.999 | 3.931 | -93.22% | lower is better |
| scan | scan.range_8_10_end.warm.elapsed_us_p95 | 61.195 | 4.724 | -92.28% | lower is better |
| scan | scan.range_8_10_end.warm.elapsed_us_p99 | 61.195 | 4.724 | -92.28% | lower is better |
| scan | scan.range_8_10_end.warm.first_row_us_p50 | 39.128 | 1.767 | -95.48% | lower is better |
| scan | scan.range_8_10_end.warm.first_row_us_p95 | 42.272 | 2.502 | -94.08% | lower is better |
| scan | scan.range_8_10_end.warm.first_row_us_p99 | 42.272 | 2.502 | -94.08% | lower is better |
| scan | scan.range_8_10_end.warm.points_per_second | 1361910.7607973989 | 19366943.049083095 | +1322.04% | higher is better |
| scan | scan.range_8_10_start.first_access.elapsed_us_p50 | 2081.98 | 1291.39 | -37.97% | lower is better |
| scan | scan.range_8_10_start.first_access.elapsed_us_p95 | 2081.98 | 1291.39 | -37.97% | lower is better |
| scan | scan.range_8_10_start.first_access.elapsed_us_p99 | 2081.98 | 1291.39 | -37.97% | lower is better |
| scan | scan.range_8_10_start.first_access.first_row_us_p50 | 2056.35 | 1287.2 | -37.40% | lower is better |
| scan | scan.range_8_10_start.first_access.first_row_us_p95 | 2056.35 | 1287.2 | -37.40% | lower is better |
| scan | scan.range_8_10_start.first_access.first_row_us_p99 | 2056.35 | 1287.2 | -37.40% | lower is better |
| scan | scan.range_8_10_start.first_access.points_per_second | 38424.96085457113 | 61948.7528941683 | +61.22% | higher is better |
| scan | scan.range_8_10_start.warm.elapsed_us_p50 | 62.088 | 3.904 | -93.71% | lower is better |
| scan | scan.range_8_10_start.warm.elapsed_us_p95 | 64.53 | 4.773 | -92.60% | lower is better |
| scan | scan.range_8_10_start.warm.elapsed_us_p99 | 64.53 | 4.773 | -92.60% | lower is better |
| scan | scan.range_8_10_start.warm.first_row_us_p50 | 39.051 | 1.763 | -95.49% | lower is better |
| scan | scan.range_8_10_start.warm.first_row_us_p95 | 41.116 | 2.333 | -94.33% | lower is better |
| scan | scan.range_8_10_start.warm.first_row_us_p99 | 41.116 | 2.333 | -94.33% | lower is better |
| scan | scan.range_8_10_start.warm.points_per_second | 1273206.171866918 | 19301526.026901502 | +1415.98% | higher is better |
| scan | scan.range_8_1_end.first_access.elapsed_us_p50 | 1476.97 | 1507.93 | +2.10% | lower is better |
| scan | scan.range_8_1_end.first_access.elapsed_us_p95 | 1476.97 | 1507.93 | +2.10% | lower is better |
| scan | scan.range_8_1_end.first_access.elapsed_us_p99 | 1476.97 | 1507.93 | +2.10% | lower is better |
| scan | scan.range_8_1_end.first_access.first_row_us_p50 | 1475.78 | 1507.03 | +2.12% | lower is better |
| scan | scan.range_8_1_end.first_access.first_row_us_p95 | 1475.78 | 1507.03 | +2.12% | lower is better |
| scan | scan.range_8_1_end.first_access.first_row_us_p99 | 1475.78 | 1507.03 | +2.12% | lower is better |
| scan | scan.range_8_1_end.first_access.points_per_second | 5416.494580120111 | 5305.286054392445 | -2.05% | higher is better |
| scan | scan.range_8_1_end.warm.elapsed_us_p50 | 39.363 | 2.096 | -94.68% | lower is better |
| scan | scan.range_8_1_end.warm.elapsed_us_p95 | 40.751 | 3.117 | -92.35% | lower is better |
| scan | scan.range_8_1_end.warm.elapsed_us_p99 | 40.751 | 3.117 | -92.35% | lower is better |
| scan | scan.range_8_1_end.warm.first_row_us_p50 | 38.857 | 1.754 | -95.49% | lower is better |
| scan | scan.range_8_1_end.warm.first_row_us_p95 | 40.236 | 2.698 | -93.29% | lower is better |
| scan | scan.range_8_1_end.warm.first_row_us_p99 | 40.236 | 2.698 | -93.29% | lower is better |
| scan | scan.range_8_1_end.warm.points_per_second | 200610.60853974283 | 3332639.03353468 | +1561.25% | higher is better |
| scan | scan.range_8_1_start.first_access.elapsed_us_p50 | 2070.16 | 1365.25 | -34.05% | lower is better |
| scan | scan.range_8_1_start.first_access.elapsed_us_p95 | 2070.16 | 1365.25 | -34.05% | lower is better |
| scan | scan.range_8_1_start.first_access.elapsed_us_p99 | 2070.16 | 1365.25 | -34.05% | lower is better |
| scan | scan.range_8_1_start.first_access.first_row_us_p50 | 2064.96 | 1364.24 | -33.93% | lower is better |
| scan | scan.range_8_1_start.first_access.first_row_us_p95 | 2064.96 | 1364.24 | -33.93% | lower is better |
| scan | scan.range_8_1_start.first_access.first_row_us_p99 | 2064.96 | 1364.24 | -33.93% | lower is better |
| scan | scan.range_8_1_start.first_access.points_per_second | 3864.4355991807397 | 5859.732649697858 | +51.63% | higher is better |
| scan | scan.range_8_1_start.warm.elapsed_us_p50 | 43.442 | 2.108 | -95.15% | lower is better |
| scan | scan.range_8_1_start.warm.elapsed_us_p95 | 46.709 | 3.437 | -92.64% | lower is better |
| scan | scan.range_8_1_start.warm.elapsed_us_p99 | 46.709 | 3.437 | -92.64% | lower is better |
| scan | scan.range_8_1_start.warm.first_row_us_p50 | 39.231 | 1.742 | -95.56% | lower is better |
| scan | scan.range_8_1_start.warm.first_row_us_p95 | 42.366 | 2.993 | -92.94% | lower is better |
| scan | scan.range_8_1_start.warm.first_row_us_p99 | 42.366 | 2.993 | -92.94% | lower is better |
| scan | scan.range_8_1_start.warm.points_per_second | 180906.4544030935 | 3184079.6019900497 | +1660.07% | higher is better |
| scan | scan.range_8_250_start.first_access.elapsed_us_p50 | 2586.83 | 2195.82 | -15.12% | lower is better |
| scan | scan.range_8_250_start.first_access.elapsed_us_p95 | 2586.83 | 2195.82 | -15.12% | lower is better |
| scan | scan.range_8_250_start.first_access.elapsed_us_p99 | 2586.83 | 2195.82 | -15.12% | lower is better |
| scan | scan.range_8_250_start.first_access.first_row_us_p50 | 2061.72 | 2140.09 | +3.80% | lower is better |
| scan | scan.range_8_250_start.first_access.first_row_us_p95 | 2061.72 | 2140.09 | +3.80% | lower is better |
| scan | scan.range_8_250_start.first_access.first_row_us_p99 | 2061.72 | 2140.09 | +3.80% | lower is better |
| scan | scan.range_8_250_start.first_access.points_per_second | 773147.0564358694 | 910821.469883688 | +17.81% | higher is better |
| scan | scan.range_8_250_start.warm.elapsed_us_p50 | 560.151 | 51.966 | -90.72% | lower is better |
| scan | scan.range_8_250_start.warm.elapsed_us_p95 | 578.569 | 54.145 | -90.64% | lower is better |
| scan | scan.range_8_250_start.warm.elapsed_us_p99 | 578.569 | 54.145 | -90.64% | lower is better |
| scan | scan.range_8_250_start.warm.first_row_us_p50 | 39.325 | 2.987 | -92.40% | lower is better |
| scan | scan.range_8_250_start.warm.first_row_us_p95 | 39.669 | 4.404 | -88.90% | lower is better |
| scan | scan.range_8_250_start.warm.first_row_us_p99 | 39.669 | 4.404 | -88.90% | lower is better |
| scan | scan.range_8_250_start.warm.points_per_second | 3530211.7729914975 | 38029862.9498814 | +977.27% | higher is better |
| scan | timestamps | 250.0 | 250.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc0 | disk_bytes | 257509.0 | 257525.0 | +0.01% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | durable_import_seconds | 1.76314 | 1.76262 | -0.03% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b16_apibatch_w1_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | latency_p50_us | 2810.26 | 2805.84 | -0.16% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | latency_p95_us | 2984.67 | 2991.52 | +0.23% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | latency_p99_us | 3075.73 | 3102.2 | +0.86% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | load.latency_us_p50 | 2810.26 | 2805.84 | -0.16% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | load.latency_us_p95 | 2984.67 | 2991.52 | +0.23% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | load.latency_us_p99 | 3075.73 | 3102.2 | +0.86% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | max_queue_wait_us | 9.0 | 8.0 | -11.11% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | points_per_second | 5671.7 | 5673.37 | +0.03% | higher is better |
| write_s1000_b16_apibatch_w1_gc0 | queue_wait_us | 715.0 | 684.0 | -4.34% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc0 | transactions_per_second | 354.481 | 354.586 | +0.03% | higher is better |
| write_s1000_b16_apibatch_w1_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc0 | wal_sync_us | 1702471.0 | 1704564.0 | +0.12% | compare directly |
| write_s1000_b16_apibatch_w1_gc0 | write_calls | 625.0 | 625.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc0 | write_seconds | 1.76314 | 1.76262 | -0.03% | lower is better |
| write_s1000_b16_apibatch_w1_gc0 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc1 | disk_bytes | 257509.0 | 257525.0 | +0.01% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | durable_import_seconds | 1.76559 | 1.7589 | -0.38% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b16_apibatch_w1_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | latency_p50_us | 2809.87 | 2805.23 | -0.17% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | latency_p95_us | 2992.29 | 2962.51 | -1.00% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | latency_p99_us | 3100.76 | 3080.02 | -0.67% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | load.latency_us_p50 | 2809.87 | 2805.23 | -0.17% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | load.latency_us_p95 | 2992.29 | 2962.51 | -1.00% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | load.latency_us_p99 | 3100.76 | 3080.02 | -0.67% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | max_queue_wait_us | 9.0 | 8.0 | -11.11% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | points_per_second | 5663.83 | 5685.36 | +0.38% | higher is better |
| write_s1000_b16_apibatch_w1_gc1 | queue_wait_us | 681.0 | 677.0 | -0.59% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc1 | transactions_per_second | 353.989 | 355.335 | +0.38% | higher is better |
| write_s1000_b16_apibatch_w1_gc1 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc1 | wal_sync_us | 1704082.0 | 1701904.0 | -0.13% | compare directly |
| write_s1000_b16_apibatch_w1_gc1 | write_calls | 625.0 | 625.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w1_gc1 | write_seconds | 1.76559 | 1.7589 | -0.38% | lower is better |
| write_s1000_b16_apibatch_w1_gc1 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc0 | disk_bytes | 257593.0 | 257609.0 | +0.01% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | durable_import_seconds | 1.7992 | 1.79915 | -0.00% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b16_apibatch_w4_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | latency_p50_us | 11418.3 | 11412.3 | -0.05% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | latency_p95_us | 11718.4 | 11705.4 | -0.11% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | latency_p99_us | 12272.8 | 13166.8 | +7.28% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | load.latency_us_p50 | 11418.3 | 11412.3 | -0.05% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | load.latency_us_p95 | 11718.4 | 11705.4 | -0.11% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | load.latency_us_p99 | 12272.8 | 13166.8 | +7.28% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | max_queue_wait_us | 10611.0 | 10522.0 | -0.84% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | points_per_second | 5558.02 | 5558.18 | +0.00% | higher is better |
| write_s1000_b16_apibatch_w4_gc0 | queue_wait_us | 5388224.0 | 5386376.0 | -0.03% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc0 | transactions_per_second | 349.044 | 349.054 | +0.00% | higher is better |
| write_s1000_b16_apibatch_w4_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc0 | wal_sync_us | 1710718.0 | 1712363.0 | +0.10% | compare directly |
| write_s1000_b16_apibatch_w4_gc0 | write_calls | 628.0 | 628.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc0 | write_seconds | 1.7992 | 1.79915 | -0.00% | lower is better |
| write_s1000_b16_apibatch_w4_gc0 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc1 | disk_bytes | 257593.0 | 257609.0 | +0.01% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | durable_import_seconds | 0.82337 | 0.820108 | -0.40% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b16_apibatch_w4_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | latency_p50_us | 5713.05 | 5709.7 | -0.06% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | latency_p95_us | 5952.73 | 5929.05 | -0.40% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | latency_p99_us | 6073.43 | 6012.56 | -1.00% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | load.latency_us_p50 | 5713.05 | 5709.7 | -0.06% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | load.latency_us_p95 | 5952.73 | 5929.05 | -0.40% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | load.latency_us_p99 | 6073.43 | 6012.56 | -1.00% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | max_queue_wait_us | 3245.0 | 3211.0 | -1.05% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | points_per_second | 12145.2 | 12193.5 | +0.40% | higher is better |
| write_s1000_b16_apibatch_w4_gc1 | queue_wait_us | 1347941.0 | 1380227.0 | +2.40% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc1 | transactions_per_second | 762.719 | 765.752 | +0.40% | higher is better |
| write_s1000_b16_apibatch_w4_gc1 | wal_max_group | 4.0 | 4.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc1 | wal_sync_us | 782416.0 | 781211.0 | -0.15% | compare directly |
| write_s1000_b16_apibatch_w4_gc1 | write_calls | 628.0 | 628.0 | +0.00% | compare directly |
| write_s1000_b16_apibatch_w4_gc1 | write_seconds | 0.82337 | 0.820108 | -0.40% | lower is better |
| write_s1000_b16_apibatch_w4_gc1 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc0 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | durable_import_seconds | 0.12734 | 0.124709 | -2.07% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b256_apibatch_w1_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | latency_p50_us | 3170.76 | 3107.96 | -1.98% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | latency_p95_us | 3358.09 | 3258.72 | -2.96% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | latency_p99_us | 4075.14 | 3394.44 | -16.70% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | load.latency_us_p50 | 3170.76 | 3107.96 | -1.98% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | load.latency_us_p95 | 3358.09 | 3258.72 | -2.96% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | load.latency_us_p99 | 4075.14 | 3394.44 | -16.70% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | max_queue_wait_us | 33.0 | 30.0 | -9.09% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | points_per_second | 78529.8 | 80186.9 | +2.11% | higher is better |
| write_s1000_b256_apibatch_w1_gc0 | queue_wait_us | 975.0 | 953.0 | -2.26% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc0 | transactions_per_second | 314.119 | 320.748 | +2.11% | higher is better |
| write_s1000_b256_apibatch_w1_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc0 | wal_sync_us | 116955.0 | 116437.0 | -0.44% | compare directly |
| write_s1000_b256_apibatch_w1_gc0 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc0 | write_seconds | 0.12734 | 0.124709 | -2.07% | lower is better |
| write_s1000_b256_apibatch_w1_gc0 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc1 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | durable_import_seconds | 0.126803 | 0.12518 | -1.28% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b256_apibatch_w1_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | latency_p50_us | 3148.78 | 3137.14 | -0.37% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | latency_p95_us | 3295.31 | 3264.64 | -0.93% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | latency_p99_us | 4902.33 | 3450.11 | -29.62% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | load.latency_us_p50 | 3148.78 | 3137.14 | -0.37% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | load.latency_us_p95 | 3295.31 | 3264.64 | -0.93% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | load.latency_us_p99 | 4902.33 | 3450.11 | -29.62% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | max_queue_wait_us | 32.0 | 40.0 | +25.00% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | points_per_second | 78862.5 | 79885.0 | +1.30% | higher is better |
| write_s1000_b256_apibatch_w1_gc1 | queue_wait_us | 954.0 | 983.0 | +3.04% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc1 | transactions_per_second | 315.45 | 319.54 | +1.30% | higher is better |
| write_s1000_b256_apibatch_w1_gc1 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc1 | wal_sync_us | 115892.0 | 116549.0 | +0.57% | compare directly |
| write_s1000_b256_apibatch_w1_gc1 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w1_gc1 | write_seconds | 0.126803 | 0.12518 | -1.28% | lower is better |
| write_s1000_b256_apibatch_w1_gc1 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc0 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | durable_import_seconds | 0.127036 | 0.124501 | -2.00% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b256_apibatch_w4_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | latency_p50_us | 12557.1 | 12355.5 | -1.61% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | latency_p95_us | 12934.9 | 13780.7 | +6.54% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | latency_p99_us | 13067.5 | 13964.3 | +6.86% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | load.latency_us_p50 | 12557.1 | 12355.5 | -1.61% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | load.latency_us_p95 | 12934.9 | 13780.7 | +6.54% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | load.latency_us_p99 | 13067.5 | 13964.3 | +6.86% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | max_queue_wait_us | 9897.0 | 10886.0 | +9.99% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | points_per_second | 78718.1 | 80320.7 | +2.04% | higher is better |
| write_s1000_b256_apibatch_w4_gc0 | queue_wait_us | 361825.0 | 355440.0 | -1.76% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc0 | transactions_per_second | 314.872 | 321.283 | +2.04% | higher is better |
| write_s1000_b256_apibatch_w4_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc0 | wal_sync_us | 116401.0 | 116159.0 | -0.21% | compare directly |
| write_s1000_b256_apibatch_w4_gc0 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc0 | write_seconds | 0.127036 | 0.124501 | -2.00% | lower is better |
| write_s1000_b256_apibatch_w4_gc0 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc1 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | durable_import_seconds | 0.0668426 | 0.0652572 | -2.37% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s1000_b256_apibatch_w4_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | latency_p50_us | 6634.13 | 6488.71 | -2.19% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | latency_p95_us | 6920.6 | 6780.5 | -2.02% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | latency_p99_us | 6948.66 | 6843.48 | -1.51% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | load.latency_us_p50 | 6634.13 | 6488.71 | -2.19% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | load.latency_us_p95 | 6920.6 | 6780.5 | -2.02% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | load.latency_us_p99 | 6948.66 | 6843.48 | -1.51% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | max_queue_wait_us | 3638.0 | 3480.0 | -4.34% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | points_per_second | 149605.0 | 153240.0 | +2.43% | higher is better |
| write_s1000_b256_apibatch_w4_gc1 | queue_wait_us | 127039.0 | 124967.0 | -1.63% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | timestamps | 10.0 | 10.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc1 | transactions_per_second | 598.421 | 612.96 | +2.43% | higher is better |
| write_s1000_b256_apibatch_w4_gc1 | wal_max_group | 3.0 | 3.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc1 | wal_sync_us | 59148.0 | 59224.0 | +0.13% | compare directly |
| write_s1000_b256_apibatch_w4_gc1 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s1000_b256_apibatch_w4_gc1 | write_seconds | 0.0668426 | 0.0652572 | -2.37% | lower is better |
| write_s1000_b256_apibatch_w4_gc1 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc0 | disk_bytes | 257509.0 | 257525.0 | +0.01% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | durable_import_seconds | 1.7586 | 1.75923 | +0.04% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w1_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b16_apibatch_w1_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w1_gc0 | latency_p50_us | 2804.25 | 2799.25 | -0.18% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | latency_p95_us | 2938.45 | 2964.28 | +0.88% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | latency_p99_us | 2996.86 | 3057.04 | +2.01% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | load.latency_us_p50 | 2804.25 | 2799.25 | -0.18% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | load.latency_us_p95 | 2938.45 | 2964.28 | +0.88% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | load.latency_us_p99 | 2996.86 | 3057.04 | +2.01% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | max_queue_wait_us | 9.0 | 9.0 | +0.00% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | points_per_second | 5686.34 | 5684.29 | -0.04% | higher is better |
| write_s100_b16_apibatch_w1_gc0 | queue_wait_us | 654.0 | 662.0 | +1.22% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc0 | transactions_per_second | 355.396 | 355.268 | -0.04% | higher is better |
| write_s100_b16_apibatch_w1_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc0 | wal_sync_us | 1701455.0 | 1698732.0 | -0.16% | compare directly |
| write_s100_b16_apibatch_w1_gc0 | write_calls | 625.0 | 625.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc0 | write_seconds | 1.7586 | 1.75923 | +0.04% | lower is better |
| write_s100_b16_apibatch_w1_gc0 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc1 | disk_bytes | 257509.0 | 257525.0 | +0.01% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | durable_import_seconds | 1.7593 | 1.75694 | -0.13% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w1_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b16_apibatch_w1_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w1_gc1 | latency_p50_us | 2802.71 | 2797.45 | -0.19% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | latency_p95_us | 2965.79 | 2959.06 | -0.23% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | latency_p99_us | 3087.18 | 3089.45 | +0.07% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | load.latency_us_p50 | 2802.71 | 2797.45 | -0.19% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | load.latency_us_p95 | 2965.79 | 2959.06 | -0.23% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | load.latency_us_p99 | 3087.18 | 3089.45 | +0.07% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | max_queue_wait_us | 9.0 | 15.0 | +66.67% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | points_per_second | 5684.09 | 5691.73 | +0.13% | higher is better |
| write_s100_b16_apibatch_w1_gc1 | queue_wait_us | 677.0 | 679.0 | +0.30% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc1 | transactions_per_second | 355.256 | 355.733 | +0.13% | higher is better |
| write_s100_b16_apibatch_w1_gc1 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc1 | wal_sync_us | 1700968.0 | 1701677.0 | +0.04% | compare directly |
| write_s100_b16_apibatch_w1_gc1 | write_calls | 625.0 | 625.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w1_gc1 | write_seconds | 1.7593 | 1.75694 | -0.13% | lower is better |
| write_s100_b16_apibatch_w1_gc1 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc0 | disk_bytes | 257593.0 | 257609.0 | +0.01% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | durable_import_seconds | 1.79805 | 1.79361 | -0.25% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w4_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b16_apibatch_w4_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w4_gc0 | latency_p50_us | 11426.1 | 11382.6 | -0.38% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | latency_p95_us | 11703.7 | 11688.0 | -0.13% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | latency_p99_us | 12260.5 | 12956.2 | +5.67% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | load.latency_us_p50 | 11426.1 | 11382.6 | -0.38% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | load.latency_us_p95 | 11703.7 | 11688.0 | -0.13% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | load.latency_us_p99 | 12260.5 | 12956.2 | +5.67% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | max_queue_wait_us | 10327.0 | 10583.0 | +2.48% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | points_per_second | 5561.58 | 5575.34 | +0.25% | higher is better |
| write_s100_b16_apibatch_w4_gc0 | queue_wait_us | 5382152.0 | 5372101.0 | -0.19% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc0 | transactions_per_second | 349.268 | 350.131 | +0.25% | higher is better |
| write_s100_b16_apibatch_w4_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc0 | wal_sync_us | 1715093.0 | 1707333.0 | -0.45% | compare directly |
| write_s100_b16_apibatch_w4_gc0 | write_calls | 628.0 | 628.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc0 | write_seconds | 1.79805 | 1.79361 | -0.25% | lower is better |
| write_s100_b16_apibatch_w4_gc0 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc1 | disk_bytes | 257593.0 | 257609.0 | +0.01% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | durable_import_seconds | 0.819265 | 0.810847 | -1.03% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w4_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b16_apibatch_w4_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b16_apibatch_w4_gc1 | latency_p50_us | 5714.14 | 5670.58 | -0.76% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | latency_p95_us | 5947.61 | 5910.65 | -0.62% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | latency_p99_us | 6100.32 | 6041.91 | -0.96% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | load.latency_us_p50 | 5714.14 | 5670.58 | -0.76% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | load.latency_us_p95 | 5947.61 | 5910.65 | -0.62% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | load.latency_us_p99 | 6100.32 | 6041.91 | -0.96% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | max_queue_wait_us | 3150.0 | 3151.0 | +0.03% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | points_per_second | 12206.1 | 12332.8 | +1.04% | higher is better |
| write_s100_b16_apibatch_w4_gc1 | queue_wait_us | 1379008.0 | 1356485.0 | -1.63% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc1 | transactions_per_second | 766.541 | 774.498 | +1.04% | higher is better |
| write_s100_b16_apibatch_w4_gc1 | wal_max_group | 4.0 | 4.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc1 | wal_sync_us | 778828.0 | 774338.0 | -0.58% | compare directly |
| write_s100_b16_apibatch_w4_gc1 | write_calls | 628.0 | 628.0 | +0.00% | compare directly |
| write_s100_b16_apibatch_w4_gc1 | write_seconds | 0.819265 | 0.810847 | -1.03% | lower is better |
| write_s100_b16_apibatch_w4_gc1 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc0 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | durable_import_seconds | 0.124392 | 0.123739 | -0.52% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w1_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b256_apibatch_w1_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w1_gc0 | latency_p50_us | 3105.02 | 3084.51 | -0.66% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | latency_p95_us | 3229.19 | 3239.28 | +0.31% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | latency_p99_us | 3365.57 | 3271.43 | -2.80% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | load.latency_us_p50 | 3105.02 | 3084.51 | -0.66% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | load.latency_us_p95 | 3229.19 | 3239.28 | +0.31% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | load.latency_us_p99 | 3365.57 | 3271.43 | -2.80% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | max_queue_wait_us | 27.0 | 28.0 | +3.70% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | points_per_second | 80391.2 | 80815.1 | +0.53% | higher is better |
| write_s100_b256_apibatch_w1_gc0 | queue_wait_us | 762.0 | 762.0 | +0.00% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc0 | transactions_per_second | 321.565 | 323.26 | +0.53% | higher is better |
| write_s100_b256_apibatch_w1_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc0 | wal_sync_us | 115727.0 | 116573.0 | +0.73% | compare directly |
| write_s100_b256_apibatch_w1_gc0 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc0 | write_seconds | 0.124392 | 0.123739 | -0.52% | lower is better |
| write_s100_b256_apibatch_w1_gc0 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc1 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | durable_import_seconds | 0.124516 | 0.123221 | -1.04% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w1_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b256_apibatch_w1_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w1_gc1 | latency_p50_us | 3088.34 | 3057.11 | -1.01% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | latency_p95_us | 3235.02 | 3260.78 | +0.80% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | latency_p99_us | 4937.97 | 3372.07 | -31.71% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | load.latency_us_p50 | 3088.34 | 3057.11 | -1.01% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | load.latency_us_p95 | 3235.02 | 3260.78 | +0.80% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | load.latency_us_p99 | 4937.97 | 3372.07 | -31.71% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | max_queue_wait_us | 27.0 | 28.0 | +3.70% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | points_per_second | 80311.2 | 81154.9 | +1.05% | higher is better |
| write_s100_b256_apibatch_w1_gc1 | queue_wait_us | 750.0 | 757.0 | +0.93% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc1 | transactions_per_second | 321.245 | 324.62 | +1.05% | higher is better |
| write_s100_b256_apibatch_w1_gc1 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc1 | wal_sync_us | 115878.0 | 116211.0 | +0.29% | compare directly |
| write_s100_b256_apibatch_w1_gc1 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w1_gc1 | write_seconds | 0.124516 | 0.123221 | -1.04% | lower is better |
| write_s100_b256_apibatch_w1_gc1 | writers | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc0 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | durable_import_seconds | 0.126322 | 0.122356 | -3.14% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w4_gc0 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b256_apibatch_w4_gc0 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w4_gc0 | latency_p50_us | 12464.1 | 12157.7 | -2.46% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | latency_p95_us | 13946.3 | 12348.1 | -11.46% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | latency_p99_us | 14374.3 | 12429.6 | -13.53% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | load.latency_us_p50 | 12464.1 | 12157.7 | -2.46% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | load.latency_us_p95 | 13946.3 | 12348.1 | -11.46% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | load.latency_us_p99 | 14374.3 | 12429.6 | -13.53% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | max_queue_wait_us | 11233.0 | 9430.0 | -16.05% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | points_per_second | 79162.7 | 81729.0 | +3.24% | higher is better |
| write_s100_b256_apibatch_w4_gc0 | queue_wait_us | 359721.0 | 348220.0 | -3.20% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc0 | transactions_per_second | 316.651 | 326.916 | +3.24% | higher is better |
| write_s100_b256_apibatch_w4_gc0 | wal_max_group | 1.0 | 1.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc0 | wal_sync_us | 116324.0 | 115654.0 | -0.58% | compare directly |
| write_s100_b256_apibatch_w4_gc0 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc0 | write_seconds | 0.126322 | 0.122356 | -3.14% | lower is better |
| write_s100_b256_apibatch_w4_gc0 | writers | 4.0 | 4.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc1 | disk_bytes | 241129.0 | 241145.0 | +0.01% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | durable_import_seconds | 0.0654548 | 0.0639179 | -2.35% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | explicit_compaction_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w4_gc1 | failed_batches | 0.0 | 0.0 | n/a | compare directly |
| write_s100_b256_apibatch_w4_gc1 | final_flush_seconds | 0.0 | 0.0 | n/a | lower is better |
| write_s100_b256_apibatch_w4_gc1 | latency_p50_us | 6518.8 | 6354.74 | -2.52% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | latency_p95_us | 6738.63 | 6522.85 | -3.20% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | latency_p99_us | 6790.63 | 6657.96 | -1.95% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | load.latency_us_p50 | 6518.8 | 6354.74 | -2.52% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | load.latency_us_p95 | 6738.63 | 6522.85 | -3.20% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | load.latency_us_p99 | 6790.63 | 6657.96 | -1.95% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | max_queue_wait_us | 3509.0 | 3521.0 | +0.34% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | points_per_second | 152777.0 | 156451.0 | +2.40% | higher is better |
| write_s100_b256_apibatch_w4_gc1 | queue_wait_us | 124659.0 | 122250.0 | -1.93% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | timestamps | 100.0 | 100.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc1 | transactions_per_second | 611.109 | 625.802 | +2.40% | higher is better |
| write_s100_b256_apibatch_w4_gc1 | wal_max_group | 3.0 | 3.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc1 | wal_sync_us | 59220.0 | 59311.0 | +0.15% | compare directly |
| write_s100_b256_apibatch_w4_gc1 | write_calls | 40.0 | 40.0 | +0.00% | compare directly |
| write_s100_b256_apibatch_w4_gc1 | write_seconds | 0.0654548 | 0.0639179 | -2.35% | lower is better |
| write_s100_b256_apibatch_w4_gc1 | writers | 4.0 | 4.0 | +0.00% | compare directly |
