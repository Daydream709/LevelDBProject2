// raw_scan runs the TSBS-compatible unaggregated range scan against a baseline.
package main

import (
	"context"
	"database/sql"
	"encoding/csv"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"math"
	"net/http"
	"net/url"
	"os"
	"sort"
	"strconv"
	"strings"
	"time"

	_ "github.com/lib/pq"
)

type sample struct {
	Timestamp int64
	Host      uint64
	Value     float64
}

type httpResponse struct {
	Results []struct {
		Error  string `json:"error"`
		Series []struct {
			Tags    map[string]string   `json:"tags"`
			Columns []string            `json:"columns"`
			Values  [][]json.RawMessage `json:"values"`
		} `json:"series"`
	} `json:"results"`
	Error   string `json:"error"`
	Columns []struct {
		Name string `json:"name"`
	} `json:"columns"`
	Dataset [][]json.RawMessage `json:"dataset"`
}

func parseHosts(raw string) ([]uint64, error) {
	if strings.EqualFold(strings.TrimSpace(raw), "all") {
		hosts := make([]uint64, 1000)
		for host := range hosts {
			hosts[host] = uint64(host)
		}
		return hosts, nil
	}
	var hosts []uint64
	seen := map[uint64]bool{}
	for _, part := range strings.Split(raw, ",") {
		host, err := strconv.ParseUint(strings.TrimSpace(part), 10, 64)
		if err != nil || host >= 1000 || seen[host] {
			return nil, fmt.Errorf("invalid or duplicate host index %q", part)
		}
		seen[host] = true
		hosts = append(hosts, host)
	}
	if len(hosts) == 0 {
		return nil, errors.New("host list is empty")
	}
	return hosts, nil
}

func hostNames(hosts []uint64) []string {
	values := make([]string, len(hosts))
	for i, host := range hosts {
		values[i] = fmt.Sprintf("'host_%d'", host)
	}
	return values
}

func rawSQL(hosts []uint64, metric string) string {
	if len(hosts) == 1000 {
		return fmt.Sprintf("SELECT cpu.time, tags.hostname, cpu.%s FROM cpu JOIN tags ON cpu.tags_id = tags.id WHERE cpu.time >= $1 AND cpu.time < $2 ORDER BY cpu.time, tags.hostname", metric)
	}
	names := hostNames(hosts)
	quoted := make([]string, len(names))
	for i, name := range names {
		quoted[i] = strings.Trim(name, "'")
	}
	return fmt.Sprintf("SELECT cpu.time, tags.hostname, cpu.%s FROM cpu JOIN tags ON cpu.tags_id = tags.id WHERE tags.hostname IN (%s) AND cpu.time >= $1 AND cpu.time < $2 ORDER BY cpu.time, tags.hostname",
		metric, quoteList(quoted))
}

func quoteList(values []string) string {
	for i, value := range values {
		values[i] = "'" + value + "'"
	}
	return strings.Join(values, ",")
}

func influxQL(hosts []uint64, metric string, start, end int64) string {
	if len(hosts) == 1000 {
		return fmt.Sprintf("SELECT %s FROM cpu WHERE time >= '%s' AND time < '%s' GROUP BY hostname",
			metric, time.Unix(0, start).UTC().Format(time.RFC3339Nano),
			time.Unix(0, end).UTC().Format(time.RFC3339Nano))
	}
	conditions := make([]string, len(hosts))
	for i, host := range hosts {
		conditions[i] = fmt.Sprintf("hostname = 'host_%d'", host)
	}
	return fmt.Sprintf("SELECT %s FROM cpu WHERE (%s) AND time >= '%s' AND time < '%s' GROUP BY hostname",
		metric, strings.Join(conditions, " OR "), time.Unix(0, start).UTC().Format(time.RFC3339Nano),
		time.Unix(0, end).UTC().Format(time.RFC3339Nano))
}

func questSQL(hosts []uint64, metric string, start, end int64) string {
	if len(hosts) == 1000 {
		return fmt.Sprintf("SELECT timestamp, hostname, %s FROM cpu WHERE timestamp >= '%s' AND timestamp < '%s' ORDER BY timestamp, hostname",
			metric, time.Unix(0, start).UTC().Format(time.RFC3339Nano),
			time.Unix(0, end).UTC().Format(time.RFC3339Nano))
	}
	return fmt.Sprintf("SELECT timestamp, hostname, %s FROM cpu WHERE hostname IN (%s) AND timestamp >= '%s' AND timestamp < '%s' ORDER BY timestamp, hostname",
		metric, strings.Join(hostNames(hosts), ","), time.Unix(0, start).UTC().Format(time.RFC3339Nano),
		time.Unix(0, end).UTC().Format(time.RFC3339Nano))
}

func parseTime(raw json.RawMessage) (int64, error) {
	var text string
	if err := json.Unmarshal(raw, &text); err == nil {
		parsed, err := time.Parse(time.RFC3339Nano, text)
		if err != nil {
			return 0, err
		}
		return parsed.UnixNano(), nil
	}
	var number json.Number
	if err := json.Unmarshal(raw, &number); err != nil {
		return 0, err
	}
	value, err := number.Int64()
	if err != nil {
		return 0, err
	}
	magnitude := math.Abs(float64(value))
	switch {
	case magnitude >= 1e17:
		return value, nil
	case magnitude >= 1e14:
		return value * 1_000, nil
	case magnitude >= 1e11:
		return value * 1_000_000, nil
	default:
		return value * 1_000_000_000, nil
	}
}

func parseNumber(raw json.RawMessage) (float64, error) {
	var number float64
	if err := json.Unmarshal(raw, &number); err != nil {
		var text string
		if textErr := json.Unmarshal(raw, &text); textErr != nil {
			return 0, err
		}
		return strconv.ParseFloat(text, 64)
	}
	return number, nil
}

func readHTTP(client *http.Client, target string) ([]byte, error) {
	req, err := http.NewRequest(http.MethodGet, target, nil)
	if err != nil {
		return nil, err
	}
	resp, err := client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("HTTP status %s", resp.Status)
	}
	var value json.RawMessage
	if err := json.NewDecoder(resp.Body).Decode(&value); err != nil {
		return nil, err
	}
	return value, nil
}

func runInflux(client *http.Client, target string, hosts []uint64, metric string) ([]sample, error) {
	body, err := readHTTP(client, target)
	if err != nil {
		return nil, err
	}
	var response httpResponse
	if err := json.Unmarshal(body, &response); err != nil {
		return nil, err
	}
	if response.Error != "" {
		return nil, errors.New(response.Error)
	}
	var samples []sample
	for _, result := range response.Results {
		if result.Error != "" {
			return nil, errors.New(result.Error)
		}
		for _, series := range result.Series {
			timeIndex, hostIndex, valueIndex := -1, -1, -1
			for i, name := range series.Columns {
				switch strings.ToLower(name) {
				case "time", "timestamp":
					timeIndex = i
				case "hostname":
					hostIndex = i
				case strings.ToLower(metric):
					valueIndex = i
				}
			}
			for _, row := range series.Values {
				if timeIndex < 0 || valueIndex < 0 || timeIndex >= len(row) || valueIndex >= len(row) {
					return nil, errors.New("InfluxDB response is missing time or selected field")
				}
				timestamp, err := parseTime(row[timeIndex])
				if err != nil {
					return nil, err
				}
				var host uint64
				if hostIndex >= 0 {
					var text string
					if err := json.Unmarshal(row[hostIndex], &text); err != nil {
						return nil, err
					}
					host, err = parseHostName(text)
					if err != nil {
						return nil, err
					}
				} else if len(hosts) == 1 {
					host = hosts[0]
				} else if hostName, ok := series.Tags["hostname"]; ok {
					host, err = parseHostName(hostName)
					if err != nil {
						return nil, errors.New("InfluxDB response series is missing hostname tag")
					}
				} else {
					return nil, errors.New("InfluxDB response is missing host identity")
				}
				value, err := parseNumber(row[valueIndex])
				if err != nil {
					return nil, err
				}
				samples = append(samples, sample{Timestamp: timestamp, Host: host, Value: value})
			}
		}
	}
	return samples, nil
}

func parseHostName(text string) (uint64, error) {
	if !strings.HasPrefix(text, "host_") {
		return 0, fmt.Errorf("unexpected hostname %q", text)
	}
	return strconv.ParseUint(strings.TrimPrefix(text, "host_"), 10, 64)
}

func runQuest(client *http.Client, target, metric string) ([]sample, error) {
	body, err := readHTTP(client, target)
	if err != nil {
		return nil, err
	}
	var response httpResponse
	if err := json.Unmarshal(body, &response); err != nil {
		return nil, err
	}
	if response.Error != "" {
		return nil, errors.New(response.Error)
	}
	timeIndex, hostIndex, valueIndex := -1, -1, -1
	for i, column := range response.Columns {
		switch strings.ToLower(column.Name) {
		case "time", "timestamp":
			timeIndex = i
		case "hostname":
			hostIndex = i
		case strings.ToLower(metric):
			valueIndex = i
		}
	}
	if timeIndex < 0 || hostIndex < 0 || valueIndex < 0 {
		return nil, errors.New("QuestDB response is missing time, hostname, or selected field")
	}
	var samples []sample
	for _, row := range response.Dataset {
		timestamp, err := parseTime(row[timeIndex])
		if err != nil {
			return nil, err
		}
		var hostName string
		if err := json.Unmarshal(row[hostIndex], &hostName); err != nil {
			return nil, err
		}
		host, err := parseHostName(hostName)
		if err != nil {
			return nil, err
		}
		value, err := parseNumber(row[valueIndex])
		if err != nil {
			return nil, err
		}
		samples = append(samples, sample{Timestamp: timestamp, Host: host, Value: value})
	}
	return samples, nil
}

func runTimescale(ctx context.Context, db *sql.DB, query string, start, end time.Time) ([]sample, error) {
	rows, err := db.QueryContext(ctx, query, start, end)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var samples []sample
	for rows.Next() {
		var timestamp time.Time
		var hostname string
		var value float64
		if err := rows.Scan(&timestamp, &hostname, &value); err != nil {
			return nil, err
		}
		host, err := parseHostName(hostname)
		if err != nil {
			return nil, err
		}
		samples = append(samples, sample{Timestamp: timestamp.UnixNano(), Host: host, Value: value})
	}
	return samples, rows.Err()
}

func writeCSV(path string, samples []sample) error {
	sort.Slice(samples, func(i, j int) bool {
		if samples[i].Timestamp != samples[j].Timestamp {
			return samples[i].Timestamp < samples[j].Timestamp
		}
		return samples[i].Host < samples[j].Host
	})
	file, err := os.Create(path)
	if err != nil {
		return err
	}
	defer file.Close()
	writer := csv.NewWriter(file)
	if err := writer.Write([]string{"timestamp_ns", "host", "value"}); err != nil {
		return err
	}
	for _, point := range samples {
		if err := writer.Write([]string{strconv.FormatInt(point.Timestamp, 10), strconv.FormatUint(point.Host, 10), strconv.FormatFloat(point.Value, 'g', 17, 64)}); err != nil {
			return err
		}
	}
	writer.Flush()
	return writer.Error()
}

func percentile(values []float64, p float64) float64 {
	if len(values) == 0 {
		return 0
	}
	index := int(math.Ceil(p*float64(len(values)))) - 1
	if index < 0 {
		index = 0
	}
	return values[index]
}

func main() {
	engine := flag.String("engine", "", "influxdb3_core, questdb, or timescaledb")
	baseURL := flag.String("url", "", "HTTP API base URL")
	database := flag.String("database", "benchmark", "database name")
	pgHost := flag.String("pg-host", "127.0.0.1", "PostgreSQL host")
	pgPort := flag.String("pg-port", "5432", "PostgreSQL port")
	pgUser := flag.String("pg-user", "postgres", "PostgreSQL user")
	pgPassword := flag.String("pg-password", "", "PostgreSQL password")
	hostCSV := flag.String("hosts", "", "comma-separated host indexes")
	metric := flag.String("metric", "usage_user", "cpu field to scan")
	startNS := flag.Int64("start-ns", 0, "inclusive range start in Unix nanoseconds")
	endNS := flag.Int64("end-ns", 0, "exclusive range end in Unix nanoseconds")
	iterations := flag.Int("iterations", 1, "number of measured repetitions")
	latencyPath := flag.String("latencies", "latencies.csv", "latency output CSV")
	resultPath := flag.String("results", "results.csv", "normalized result CSV")
	flag.Parse()

	if *engine == "" || *hostCSV == "" || *startNS >= *endNS || *iterations < 1 {
		fmt.Fprintln(os.Stderr, "engine, hosts, a positive range, and iterations are required")
		os.Exit(2)
	}
	hosts, err := parseHosts(*hostCSV)
	if err != nil {
		fatal(err)
	}
	start := time.Unix(0, *startNS).UTC()
	end := time.Unix(0, *endNS).UTC()
	var target, query string
	var db *sql.DB
	var httpClient *http.Client
	switch *engine {
	case "influxdb3_core":
		query = influxQL(hosts, *metric, *startNS, *endNS)
		values := url.Values{"db": {*database}, "q": {query}, "epoch": {"ns"}}
		target = strings.TrimRight(*baseURL, "/") + "/query?" + values.Encode()
		httpClient = &http.Client{Timeout: 2 * time.Minute}
	case "questdb":
		query = questSQL(hosts, *metric, *startNS, *endNS)
		target = strings.TrimRight(*baseURL, "/") + "/exec?query=" + url.QueryEscape(query)
		httpClient = &http.Client{Timeout: 2 * time.Minute}
	case "timescaledb":
		query = rawSQL(hosts, *metric)
		dsn := fmt.Sprintf("host=%s port=%s user=%s dbname=%s sslmode=disable", *pgHost, *pgPort, *pgUser, *database)
		if *pgPassword != "" {
			dsn += " password=" + *pgPassword
		}
		db, err = sql.Open("postgres", dsn)
		if err != nil {
			fatal(err)
		}
		defer db.Close()
		db.SetMaxOpenConns(1)
		if err := db.Ping(); err != nil {
			fatal(err)
		}
	default:
		fatal(fmt.Errorf("unsupported engine %q", *engine))
	}

	latencies := make([]float64, 0, *iterations)
	var final []sample
	for i := 0; i < *iterations; i++ {
		started := time.Now()
		var samples []sample
		var err error
		switch *engine {
		case "influxdb3_core":
			samples, err = runInflux(httpClient, target, hosts, *metric)
		case "questdb":
			samples, err = runQuest(httpClient, target, *metric)
		case "timescaledb":
			samples, err = runTimescale(context.Background(), db, query, start, end)
		}
		if err != nil {
			fatal(err)
		}
		latencies = append(latencies, float64(time.Since(started).Nanoseconds())/1e6)
		final = samples
	}
	if err := writeCSV(*resultPath, final); err != nil {
		fatal(err)
	}
	sort.Float64s(latencies)
	file, err := os.Create(*latencyPath)
	if err != nil {
		fatal(err)
	}
	latencyWriter := csv.NewWriter(file)
	_ = latencyWriter.Write([]string{"iteration", "latency_ms"})
	for i, latency := range latencies {
		_ = latencyWriter.Write([]string{strconv.Itoa(i), strconv.FormatFloat(latency, 'f', 6, 64)})
	}
	latencyWriter.Flush()
	if err := file.Close(); err != nil {
		fatal(err)
	}
	output := map[string]interface{}{
		"mode": "tsbs_raw_range_scan", "engine": *engine, "hosts": hosts,
		"metric": *metric, "start_ns": *startNS, "end_ns": *endNS,
		"iterations": *iterations, "returned_points": len(final),
		"p50_ms": percentile(latencies, .50), "p95_ms": percentile(latencies, .95),
		"p99_ms": percentile(latencies, .99), "results": *resultPath,
		"latencies": *latencyPath,
	}
	if err := json.NewEncoder(os.Stdout).Encode(output); err != nil {
		fatal(err)
	}
}

func fatal(err error) {
	fmt.Fprintln(os.Stderr, "tsbs_raw_scan:", err)
	os.Exit(1)
}
