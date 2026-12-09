FROM python:3.12-slim

WORKDIR /app
COPY services/l3/cell /app/cell
COPY public/l4/flow-gate /app/bin/flow-gate
COPY services/l4/run_cell.py /app/

ENTRYPOINT ["python3", "/app/run_cell.py"]
