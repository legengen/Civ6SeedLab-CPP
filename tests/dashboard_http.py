"""统计看板测试共用的临时 HTTP 服务，不使用用户的实例或任务库。"""
from contextlib import contextmanager
from http.client import HTTPConnection
import json
import threading

from discovery_web import server


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


@contextmanager
def serving(app):
    with server(app, 0) as http:
        loop = threading.Thread(target=http.serve_forever, kwargs={'poll_interval': .03})
        loop.start()

        def request(path='state', body=None, expected=200, **headers):
            conn = HTTPConnection('127.0.0.1', http.server_port, timeout=10)
            try:
                headers.setdefault('Content-Type', 'application/json')
                conn.request('GET' if body is None else 'POST', '/api/' + path,
                             None if body is None else json.dumps(body), headers)
                response = conn.getresponse()
                data = json.loads(response.read())
                check(response.status == expected, f'{path} 返回 {response.status}：{data.get("error")}')
                return data
            finally:
                conn.close()

        try:
            yield request
        finally:
            http.shutdown()
            loop.join()
            app.pause.set()
            if app.worker:
                app.worker.join(15)
                check(not app.worker.is_alive(), '后台线程未退出')
