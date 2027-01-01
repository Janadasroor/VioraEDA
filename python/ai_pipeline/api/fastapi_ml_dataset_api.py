# Copyright 2026 Janada Sroor
# SPDX-License-Identifier: Apache-2.0

import hmac
import json
import logging
import os
from pathlib import Path
import tempfile
import time
import threading
import traceback
import uuid
from typing import Any, Dict, List, Optional

from fastapi import FastAPI, Header, HTTPException, Request
from pydantic import BaseModel, Field

from .ml_dataset_api import SimulationDatasetService, VioCmdRunner, _utc_now_iso


class _BasePayloadModel(BaseModel):
    class Config:
        extra = "allow"


class SimulateRequest(_BasePayloadModel):
    schematic_path: str
    analysis: Optional[str] = "tran"
    stop: Optional[str] = None
    step: Optional[str] = None
    signals: List[str] = Field(default_factory=list)
    measures: List[str] = Field(default_factory=list)
    labels: Dict[str, Any] = Field(default_factory=dict)
    tags: Dict[str, Any] = Field(default_factory=dict)
    metadata: Dict[str, Any] = Field(default_factory=dict)
    derived_labels: List[Dict[str, Any]] = Field(default_factory=list)
    result_filters: List[Dict[str, Any]] = Field(default_factory=list)
    discard_filtered: bool = False


class BatchRequest(_BasePayloadModel):
    jobs: List[Dict[str, Any]]
    concurrency: int = 4
    output_path: Optional[str] = None
    fail_fast: bool = False
    inline_results: bool = False


class SweepRequest(_BasePayloadModel):
    template_schematic_path: str
    parameters: List[Dict[str, Any]]
    job_template: Dict[str, Any] = Field(default_factory=dict)
    variant_dir: Optional[str] = None
    sampling: Dict[str, Any] = Field(default_factory=dict)
    split_ratios: Dict[str, Any] = Field(default_factory=dict)
    constraints: List[Dict[str, Any]] = Field(default_factory=list)
    concurrency: int = 4
    output_path: Optional[str] = None
    fail_fast: bool = False
    inline_results: bool = False


class VoltageDividerClassificationRequest(_BasePayloadModel):
    output_path: Optional[str] = None
    netlist_dir: Optional[str] = None
    vin_values: List[float] = Field(default_factory=list)
    r1_values: List[int] = Field(default_factory=list)
    r2_values: List[int] = Field(default_factory=list)
    inline_results: bool = False


class AsyncJobAccepted(BaseModel):
    ok: bool = True
    job_id: str
    status: str
    created_at: str
    kind: str


class InMemoryJobStore:
    def __init__(self, persist_path: Optional[str] = None) -> None:
        self._jobs: Dict[str, Dict[str, Any]] = {}
        self._lock = threading.Lock()
        self._persist_path = Path(persist_path).expanduser().resolve() if persist_path else None
        self._load_from_disk()

    def _load_from_disk(self) -> None:
        if not self._persist_path or not self._persist_path.exists():
            return
        try:
            loaded = json.loads(self._persist_path.read_text(encoding="utf-8"))
        except Exception as exc:
            logging.getLogger(__name__).warning("Failed to load job store %s: %s", self._persist_path, exc)
            return
        if not isinstance(loaded, dict):
            return
        jobs = loaded.get("jobs", {})
        if not isinstance(jobs, dict):
            return
        repaired: Dict[str, Dict[str, Any]] = {}
        for job_id, record in jobs.items():
            if not isinstance(record, dict):
                continue
            restored = dict(record)
            if restored.get("status") in {"queued", "running"}:
                restored["status"] = "failed"
                restored["finished_at"] = _utc_now_iso()
                restored["error"] = {
                    "message": "Job was interrupted by a previous process shutdown.",
                }
            repaired[str(job_id)] = restored
        self._jobs = repaired

    def _persist_to_disk(self) -> None:
        if not self._persist_path:
            return
        self._persist_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "saved_at": _utc_now_iso(),
            "jobs": self._jobs,
        }
        data = json.dumps(payload, ensure_ascii=True, indent=2)
        fd, tmp_name = tempfile.mkstemp(prefix=".jobs_", suffix=".tmp", dir=str(self._persist_path.parent))
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as handle:
                handle.write(data)
            os.replace(tmp_name, self._persist_path)
        except Exception:
            if os.path.exists(tmp_name):
                os.unlink(tmp_name)
            raise

    def create_job(self, kind: str, payload: Dict[str, Any]) -> Dict[str, Any]:
        job_id = str(uuid.uuid4())
        record = {
            "job_id": job_id,
            "kind": kind,
            "status": "queued",
            "created_at": _utc_now_iso(),
            "started_at": None,
            "finished_at": None,
            "payload": payload,
            "result": None,
            "error": None,
        }
        with self._lock:
            self._jobs[job_id] = record
            self._persist_to_disk()
        return dict(record)

    def get_job(self, job_id: str) -> Optional[Dict[str, Any]]:
        with self._lock:
            record = self._jobs.get(job_id)
            return dict(record) if record else None

    def update_job(self, job_id: str, **fields: Any) -> Dict[str, Any]:
        with self._lock:
            if job_id not in self._jobs:
                raise KeyError(job_id)
            self._jobs[job_id].update(fields)
            self._persist_to_disk()
            return dict(self._jobs[job_id])

    @property
    def persist_path(self) -> Optional[str]:
        return str(self._persist_path) if self._persist_path else None


class FixedWindowRateLimiter:
    def __init__(self, limit: Optional[int] = None, window_seconds: int = 60) -> None:
        self._limit = int(limit) if limit is not None else None
        self._window_seconds = max(1, int(window_seconds))
        self._lock = threading.Lock()
        self._buckets: Dict[str, Dict[str, Any]] = {}

    def check(self, key: str) -> Dict[str, Any]:
        if self._limit is None or self._limit <= 0:
            return {"allowed": True, "limit": self._limit, "remaining": None, "reset_at": None}
        now = time.time()
        with self._lock:
            bucket = self._buckets.get(key)
            if not bucket or now >= bucket["reset_at"]:
                bucket = {"count": 0, "reset_at": now + self._window_seconds}
                self._buckets[key] = bucket
            if bucket["count"] >= self._limit:
                return {
                    "allowed": False,
                    "limit": self._limit,
                    "remaining": 0,
                    "reset_at": bucket["reset_at"],
                }
            bucket["count"] += 1
            remaining = max(0, self._limit - bucket["count"])
            return {
                "allowed": True,
                "limit": self._limit,
                "remaining": remaining,
                "reset_at": bucket["reset_at"],
            }


class SecurityConfig(BaseModel):
    api_key: Optional[str] = None
    rate_limit: Optional[int] = None
    rate_window_seconds: int = 60


def _start_background_job(
    store: InMemoryJobStore,
    kind: str,
    payload: Dict[str, Any],
    runner,
) -> Dict[str, Any]:
    record = store.create_job(kind=kind, payload=payload)
    job_id = record["job_id"]

    def target() -> None:
        store.update_job(job_id, status="running", started_at=_utc_now_iso())
        try:
            result = runner(payload)
            store.update_job(job_id, status="completed", finished_at=_utc_now_iso(), result=result)
        except Exception as exc:
            logging.getLogger(__name__).exception("ML job %s failed", job_id)
            store.update_job(
                job_id,
                status="failed",
                finished_at=_utc_now_iso(),
                error={"message": str(exc)},
            )

    thread = threading.Thread(target=target, daemon=True, name=f"viospice-ml-job-{job_id[:8]}")
    thread.start()
    return record


def create_app(
    cli_path: Optional[str] = None,
    job_store_path: Optional[str] = None,
    api_key: Optional[str] = None,
    rate_limit: Optional[int] = None,
    rate_window_seconds: int = 60,
) -> FastAPI:
    service = SimulationDatasetService(VioCmdRunner(cli_path))
    job_store = InMemoryJobStore(job_store_path)
    security = SecurityConfig(
        api_key=api_key or os.environ.get("VIOSPICE_ML_API_KEY"),
        rate_limit=rate_limit if rate_limit is not None else (
            int(os.environ["VIOSPICE_ML_RATE_LIMIT"]) if os.environ.get("VIOSPICE_ML_RATE_LIMIT") else None
        ),
        rate_window_seconds=rate_window_seconds if rate_window_seconds is not None else (
            int(os.environ.get("VIOSPICE_ML_RATE_WINDOW_SECONDS", "60"))
        ),
    )
    rate_limiter = FixedWindowRateLimiter(security.rate_limit, security.rate_window_seconds)
    app = FastAPI(
        title="VioSpice ML Dataset API",
        version="0.5.0",
        description="ASGI/OpenAPI wrapper for VioSpice ML-oriented simulation, batch generation, and sweep dataset workflows.",
    )

    def require_access(request: Request, x_api_key: Optional[str] = Header(default=None)) -> None:
        if not security.api_key:
            raise HTTPException(status_code=503, detail="API key is not configured on server")
        if not x_api_key or not hmac.compare_digest(x_api_key, security.api_key):
            raise HTTPException(status_code=401, detail="Invalid or missing API key")
        client_host = request.client.host if request.client else "unknown"
        key = x_api_key or client_host
        limit_state = rate_limiter.check(key)
        if not limit_state["allowed"]:
            raise HTTPException(
                status_code=429,
                detail={
                    "message": "Rate limit exceeded",
                    "limit": limit_state["limit"],
                    "remaining": limit_state["remaining"],
                    "reset_at": limit_state["reset_at"],
                },
            )

    @app.get("/api/ml/health")
    def health() -> Dict[str, Any]:
        return {
            "ok": True,
            "service": "viospice-ml-dataset-api-fastapi",
            "created_at": _utc_now_iso(),
            "cli_path": service.runner.cli_path,
            "async_jobs": True,
            "job_store_path": job_store.persist_path,
            "auth_enabled": bool(security.api_key),
            "rate_limit": security.rate_limit,
            "rate_window_seconds": security.rate_window_seconds,
        }

    @app.post("/api/ml/simulate")
    def simulate(request: SimulateRequest, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        try:
            sample = service.run_job(request.dict())
        except Exception as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        return {"ok": sample.get("ok", False), "sample": sample}

    @app.post("/api/ml/batch")
    def batch(request: BatchRequest, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        try:
            return service.run_batch(
                jobs=request.jobs,
                concurrency=request.concurrency,
                output_path=request.output_path,
                fail_fast=request.fail_fast,
                inline_results=request.inline_results,
            )
        except Exception as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc

    @app.post("/api/ml/sweep")
    def sweep(request: SweepRequest, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        try:
            return service.run_sweep(request.dict())
        except Exception as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc

    @app.post("/api/ml/examples/voltage-divider-classification")
    def voltage_divider_classification(
        request: VoltageDividerClassificationRequest,
        http_request: Request,
        x_api_key: Optional[str] = Header(default=None),
    ) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        try:
            return service.run_voltage_divider_classification_dataset(request.dict())
        except Exception as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc

    @app.post("/api/ml/jobs/simulate", response_model=AsyncJobAccepted)
    def simulate_async(request: SimulateRequest, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        record = _start_background_job(job_store, "simulate", request.dict(), service.run_job)
        return {
            "ok": True,
            "job_id": record["job_id"],
            "status": record["status"],
            "created_at": record["created_at"],
            "kind": record["kind"],
        }

    @app.post("/api/ml/jobs/batch", response_model=AsyncJobAccepted)
    def batch_async(request: BatchRequest, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        payload = request.dict()
        record = _start_background_job(
            job_store,
            "batch",
            payload,
            lambda data: service.run_batch(
                jobs=data["jobs"],
                concurrency=data.get("concurrency", 4),
                output_path=data.get("output_path"),
                fail_fast=bool(data.get("fail_fast", False)),
                inline_results=bool(data.get("inline_results", False)),
            ),
        )
        return {
            "ok": True,
            "job_id": record["job_id"],
            "status": record["status"],
            "created_at": record["created_at"],
            "kind": record["kind"],
        }

    @app.post("/api/ml/jobs/sweep", response_model=AsyncJobAccepted)
    def sweep_async(request: SweepRequest, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        record = _start_background_job(job_store, "sweep", request.dict(), service.run_sweep)
        return {
            "ok": True,
            "job_id": record["job_id"],
            "status": record["status"],
            "created_at": record["created_at"],
            "kind": record["kind"],
        }

    @app.post("/api/ml/jobs/examples/voltage-divider-classification", response_model=AsyncJobAccepted)
    def voltage_divider_classification_async(
        request: VoltageDividerClassificationRequest,
        http_request: Request,
        x_api_key: Optional[str] = Header(default=None),
    ) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        record = _start_background_job(
            job_store,
            "voltage-divider-classification",
            request.dict(),
            service.run_voltage_divider_classification_dataset,
        )
        return {
            "ok": True,
            "job_id": record["job_id"],
            "status": record["status"],
            "created_at": record["created_at"],
            "kind": record["kind"],
        }

    @app.get("/api/ml/jobs/{job_id}")
    def get_job(job_id: str, http_request: Request, x_api_key: Optional[str] = Header(default=None)) -> Dict[str, Any]:
        require_access(http_request, x_api_key)
        record = job_store.get_job(job_id)
        if not record:
            raise HTTPException(status_code=404, detail=f"job '{job_id}' not found")
        return record

    return app


app = create_app()
